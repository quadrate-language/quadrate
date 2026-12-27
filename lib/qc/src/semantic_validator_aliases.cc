// Type aliases: collecting them, replacing them in the AST where the type itself is needed, and
// checking their declarations. See AliasExpansion in semantic_validator.h.

#include <algorithm>
#include <filesystem>
#include <functional>
#include <quadrate/qc/ast_node.h>
#include <quadrate/qc/ast_node_array_literal.h>
#include <quadrate/qc/ast_node_function.h>
#include <quadrate/qc/ast_node_global_var.h>
#include <quadrate/qc/ast_node_identifier.h>
#include <quadrate/qc/ast_node_import.h>
#include <quadrate/qc/ast_node_instruction.h>
#include <quadrate/qc/ast_node_literal.h>
#include <quadrate/qc/ast_node_parameter.h>
#include <quadrate/qc/ast_node_scoped.h>
#include <quadrate/qc/ast_node_struct_construction.h>
#include <quadrate/qc/ast_node_struct_declaration.h>
#include <quadrate/qc/ast_node_struct_field.h>
#include <quadrate/qc/ast_node_type_alias.h>
#include <quadrate/qc/ast_node_use.h>
#include <quadrate/qc/instructions.h>
#include <quadrate/qc/module_resolver.h>
#include <quadrate/qc/numeric_literal.h>
#include <quadrate/qc/semantic_validator.h>
#include <quadrate/qc/string_literal.h>
#include <quadrate/qc/type_names.h>
#include <unordered_set>

#include "ast_walk.h"

namespace Qd {

#include "semantic_validator_internal.h"

	namespace {
		std::vector<AstNodeTypeAlias*> aliasesOf(const IAstNode* root) {
			std::vector<AstNodeTypeAlias*> aliases;
			for (size_t i = 0; i < root->childCount(); i++) {
				IAstNode* child = root->child(i);
				if (child && child->type() == IAstNode::Type::TYPE_ALIAS_DECLARATION) {
					aliases.push_back(static_cast<AstNodeTypeAlias*>(child));
				}
			}
			return aliases;
		}

		// Whether a type is spelled as a struct is, `P`, `m::P` or `Box<i64>`, declared or not
		bool isSpelledAsStruct(const std::string& type) {
			const std::string base = typeBaseName(type);
			return !base.empty() && !isBuiltinTypeName(base) && base.find_first_of("[(?") == std::string::npos;
		}
	}

	void SemanticValidator::collectModuleTypeAliases(
			const IAstNode* root, const std::string& moduleName, bool mergeIntoMain, const std::string& filePath) {
		auto& aliases = mergeIntoMain ? mTypeAliases : mModuleTypeAliases[moduleName];
		const std::vector<AstNodeTypeAlias*> declared = aliasesOf(root);
		if (declared.empty()) {
			return;
		}
		const std::string file = canonicalFile(filePath.c_str());
		for (const AstNodeTypeAlias* alias : declared) {
			if (isBuiltinTypeName(alias->name())) {
				continue; // an error, and `bool` stays what it is
			}
			// The first declaration of a name holds, the program's own before any other. A second
			// one is an error: checkTypeAliases.
			aliases.try_emplace(alias->name(), alias->targetType());
			mModuleAliases[moduleName].try_emplace(alias->name(), ModuleAlias{alias->targetType(), alias->isPublic()});
			if (mergeIntoMain) {
				mAliasDeclarations.try_emplace(alias->name(), AliasDeclaration{alias, root, file});
			}
		}
		breakAliasCycles(aliases, mergeIntoMain);
	}

	// An alias defined by way of itself, `type A = B  type B = []A`, names no type. It is an error,
	// and until that is reported stands for `any`, so that whatever resolves it comes to an end.
	void SemanticValidator::breakAliasCycles(std::unordered_map<std::string, std::string>& aliases, bool report) {
		std::unordered_map<std::string, std::vector<std::string>> uses;
		for (const auto& [name, target] : aliases) {
			std::vector<std::string>& used = uses[name];
			mapTypeNames(target, [&, &table = aliases](const std::string& other, bool) {
				if (table.count(other)) {
					used.push_back(other);
				}
				return other;
			});
		}
		std::vector<std::string> circular;
		for (const auto& [start, used] : uses) {
			std::unordered_set<std::string> seen;
			std::vector<std::string> chain;
			const std::function<bool(const std::string&)> returnsToStart = [&](const std::string& name) {
				chain.push_back(name);
				for (const std::string& next : uses[name]) {
					if (next == start || (seen.insert(next).second && returnsToStart(next))) {
						return true;
					}
				}
				chain.pop_back();
				return false;
			};
			if (!used.empty() && returnsToStart(start)) {
				circular.push_back(start);
				if (report) {
					mAliasCycles[start] = chain;
				}
			}
		}
		for (const std::string& name : circular) {
			aliases[name] = "any";
		}
	}

	std::unordered_set<std::string> SemanticValidator::fileImports(const IAstNode* root) {
		std::unordered_set<std::string> imports;
		for (size_t i = 0; i < root->childCount(); i++) {
			const IAstNode* child = root->child(i);
			if (child && child->type() == IAstNode::Type::USE_STATEMENT) {
				const std::string& used = static_cast<const AstNodeUse*>(child)->module();
				imports.insert(used);
				imports.insert(getPackageFromModuleName(used));
			}
		}
		return imports;
	}

	void SemanticValidator::loadAliasedModules(
			const IAstNode* root, const std::string& package, bool reportErrors, const std::string& directory) {
		const std::vector<AstNodeTypeAlias*> aliases = aliasesOf(root);
		if (std::none_of(aliases.begin(), aliases.end(), [](const AstNodeTypeAlias* alias) {
				return alias->targetType().find("::") != std::string::npos;
			})) {
			return;
		}
		for (size_t i = 0; i < root->childCount(); i++) {
			const IAstNode* child = root->child(i);
			if (child && child->type() == IAstNode::Type::USE_STATEMENT) {
				const std::string& used = static_cast<const AstNodeUse*>(child)->module();
				// A file is merged into its user, in the order the `use` lines are read
				if (!used.ends_with(".qd")) {
					loadModuleDefinitions(used, package, reportErrors, directory);
				}
			}
		}
	}

	// What `moduleName::name` stands for, in names that mean the same outside the module; the
	// name itself when it is no alias
	std::string SemanticValidator::moduleAliasTarget(
			const std::string& moduleName, const std::string& name, std::vector<std::string>& visited) const {
		const std::string qualified = moduleName + "::" + name;
		const auto module = mModuleAliases.find(moduleName);
		if (module == mModuleAliases.end() || !module->second.count(name)) {
			return qualified;
		}
		if (std::find(visited.begin(), visited.end(), qualified) != visited.end()) {
			return "any"; // circular, which is reported where it is declared
		}
		visited.push_back(qualified);
		const std::string target =
				mapTypeNames(module->second.at(name).target, [&](const std::string& part, bool) -> std::string {
					if (const size_t colon = part.rfind("::"); colon != std::string::npos) {
						return moduleAliasTarget(part.substr(0, colon), part.substr(colon + 2), visited);
					}
					if (module->second.count(part)) {
						return moduleAliasTarget(moduleName, part, visited);
					}
					const auto structs = mModuleStructs.find(moduleName);
					const bool own = structs != mModuleStructs.end() && structs->second.count(part);
					return own && !mMergedModules.count(moduleName) ? moduleName + "::" + part : part;
				});
		visited.pop_back();
		return target;
	}

	std::string SemanticValidator::expandModuleAliases(const IAstNode* site, const std::string& type,
			const std::unordered_set<std::string>& imports, const std::string& ownModule) {
		if (type.find("::") == std::string::npos) {
			return type;
		}
		return mapTypeNames(type, [&](const std::string& written, bool) {
			const size_t colon = written.rfind("::");
			if (colon == std::string::npos) {
				return written;
			}
			const std::string moduleName = written.substr(0, colon);
			const std::string name = written.substr(colon + 2);
			const auto module = mModuleAliases.find(moduleName);
			if (module == mModuleAliases.end() || !module->second.count(name) || moduleName == ownModule ||
					!imports.count(moduleName)) {
				return written;
			}
			if (!module->second.at(name).isPublic) {
				reportError(site, ("Type alias '" + name + "' in module '" + moduleName +
										  "' is private and cannot be accessed from outside the module. Mark it as "
										  "'pub type' to export it.")
										  .c_str());
			}
			std::vector<std::string> visited;
			return moduleAliasTarget(moduleName, name, visited);
		});
	}

	void SemanticValidator::expandAliasTargets(
			IAstNode* root, const std::string& moduleName, bool mergeIntoMain, const std::string& ownModule) {
		const std::unordered_set<std::string> imports = fileImports(root);
		for (AstNodeTypeAlias* alias : aliasesOf(root)) {
			const std::string written = alias->targetType();
			const std::string target = expandModuleAliases(alias, written, imports, ownModule);
			if (target == written) {
				continue;
			}
			alias->setTargetType(target);
			auto& aliases = mergeIntoMain ? mTypeAliases : mModuleTypeAliases[moduleName];
			if (auto it = aliases.find(alias->name()); it != aliases.end() && it->second == written) {
				it->second = target;
			}
		}
	}

	bool SemanticValidator::expandStructName(
			const IAstNode* site, const AliasExpansion& in, std::string& name, std::vector<std::string>& typeArgs) {
		const auto expand = [&](const std::string& type) {
			return expandTypeAliases(
					expandModuleAliases(site, type, in.imports, in.ownModule), mTypeAliases, in.typeParams);
		};
		for (std::string& arg : typeArgs) {
			arg = expand(arg);
		}
		const std::string target = expand(name);
		if (target == name || !isSpelledAsStruct(target)) {
			return false;
		}
		const std::vector<std::string> named = typeArgsOf(target);
		if (!named.empty() && !typeArgs.empty()) {
			reportError(site, ("Type alias '" + name + "' takes no type arguments: it names '" + target + "'").c_str());
		}
		if (!named.empty()) {
			typeArgs = named;
		}
		name = typeBaseName(target);
		return true;
	}

	void SemanticValidator::expandAliases(IAstNode* node, AliasExpansion& in) {
		if (!node) {
			return;
		}
		const auto expandModules = [&](const IAstNode* site, const std::string& type) {
			return expandModuleAliases(site, type, in.imports, in.ownModule);
		};
		const auto expandChildren = [&]() {
			for (size_t i = 0; i < node->childCount(); i++) {
				expandAliases(node->child(i), in);
			}
		};
		switch (node->type()) {
		case IAstNode::Type::FUNCTION_DECLARATION: {
			auto* func = static_cast<AstNodeFunctionDeclaration*>(node);
			in.typeParams = func->typeParams();
			if (func->hasReceiver()) {
				std::string name = func->receiverType();
				std::vector<std::string> typeArgs = func->receiverTypeParams();
				if (expandStructName(func, in, name, typeArgs) || typeArgs != func->receiverTypeParams()) {
					func->setReceiver(func->receiverName(), name, typeArgs);
				}
				in.typeParams.insert(in.typeParams.end(), typeArgs.begin(), typeArgs.end());
			}
			if (in.bodies) {
				collectDeclaredNames(
						func, in.locals, [this](const std::string& name) { return !mDefinedGlobalVars.count(name); });
				in.locals.insert(func->receiverName());
				expandChildren();
				in.locals.clear();
			} else {
				for (const auto* params : {&func->inputParameters(), &func->outputParameters()}) {
					for (const auto& param : *params) {
						expandAliases(param.get(), in);
					}
				}
			}
			in.typeParams.clear();
			return;
		}
		case IAstNode::Type::TEST_DECLARATION:
			if (in.bodies) {
				collectDeclaredNames(
						node, in.locals, [this](const std::string& name) { return !mDefinedGlobalVars.count(name); });
				expandChildren();
				in.locals.clear();
			}
			return;
		case IAstNode::Type::STRUCT_DECLARATION:
			in.typeParams = static_cast<AstNodeStructDeclaration*>(node)->typeParams();
			expandChildren();
			in.typeParams.clear();
			return;
		case IAstNode::Type::STRUCT_FIELD: {
			auto* field = static_cast<AstNodeStructField*>(node);
			if (const std::string type = expandModules(field, field->typeName()); type != field->typeName()) {
				field->setTypeFromAlias(type);
			}
			break;
		}
		case IAstNode::Type::VARIABLE_DECLARATION: {
			auto* param = static_cast<AstNodeParameter*>(node);
			param->setTypeString(expandModules(param, param->typeString()));
			break;
		}
		case IAstNode::Type::GLOBAL_VAR_DECLARATION: {
			auto* var = static_cast<AstNodeGlobalVar*>(node);
			var->setTypeName(expandModules(var, var->typeName()));
			break;
		}
		case IAstNode::Type::IMPORT_STATEMENT:
			for (const auto& func : static_cast<AstNodeImport*>(node)->functions()) {
				for (const auto* params : {&func->inputParameters, &func->outputParameters}) {
					for (const auto& param : *params) {
						expandAliases(param.get(), in);
					}
				}
			}
			break;
		case IAstNode::Type::INSTRUCTION: {
			auto* inst = static_cast<AstNodeInstruction*>(node);
			if (inst->hasTypeParam()) {
				const std::string written = expandModules(inst, inst->typeParam());
				std::string type = expandTypeAliases(written, mTypeAliases, in.typeParams);
				if (const std::string_view builtin = builtinTypeAliasTarget(type); !builtin.empty()) {
					type = builtin;
				}
				// `cast` refuses a sized type, by the name written for it
				inst->setTypeParam(inst->name() == "cast" && isSizedIntType(type) ? written : type);
			}
			break;
		}
		case IAstNode::Type::ARRAY_LITERAL: {
			auto* array = static_cast<AstNodeArrayLiteral*>(node);
			if (array->hasElementType()) {
				array->setElementType(
						expandTypeAliases(expandModules(array, array->elementType()), mTypeAliases, in.typeParams));
			}
			break;
		}
		case IAstNode::Type::STRUCT_CONSTRUCTION: {
			auto* construct = static_cast<AstNodeStructConstruction*>(node);
			std::string name = construct->structName();
			std::vector<std::string> typeArgs = construct->typeArgs();
			expandStructName(construct, in, name, typeArgs);
			construct->setStructName(name);
			construct->setTypeArgs(std::move(typeArgs));
			break;
		}
		case IAstNode::Type::IDENTIFIER: {
			auto* ident = static_cast<AstNodeIdentifier*>(node);
			std::string name = ident->name();
			// Whatever else has the name comes first, as it does before a struct
			if (!in.bodies || !mTypeAliases.count(name) || in.locals.count(name) || mDefinedFunctions.count(name) ||
					mDefinedConstants.count(name) || mDefinedGlobalVars.count(name) || mDefinedStructs.count(name)) {
				break;
			}
			std::vector<std::string> typeArgs;
			if (expandStructName(ident, in, name, typeArgs) && isStructTypeName(name)) {
				ident->setConstructed(name, typeArgListOf(typeArgs));
			}
			break;
		}
		case IAstNode::Type::SCOPED_IDENTIFIER: {
			auto* scoped = static_cast<AstNodeScopedIdentifier*>(node);
			const std::string& scope = scoped->scope();
			const auto module = mModuleAliases.find(scope);
			if (!in.bodies || module == mModuleAliases.end() || !module->second.count(scoped->name()) ||
					mDefinedEnums.count(scope) || mModuleFunctions[scope].count(scoped->name()) ||
					mModuleConstants[scope].count(scoped->name())) {
				break;
			}
			std::string name = scope + "::" + scoped->name();
			std::vector<std::string> typeArgs;
			if (expandStructName(scoped, in, name, typeArgs) && isStructTypeName(name)) {
				const size_t colon = name.rfind("::");
				// A struct merged into the program has a bare name, and the module's name as well
				scoped->setConstructed(colon == std::string::npos ? scope : name.substr(0, colon),
						colon == std::string::npos ? name : name.substr(colon + 2), typeArgListOf(typeArgs));
			}
			break;
		}
		default:
			break;
		}
		expandChildren();
	}

	void SemanticValidator::checkTypeAliases(IAstNode* root) {
		const std::vector<AstNodeTypeAlias*> aliases = aliasesOf(root);
		if (aliases.empty()) {
			return;
		}
		const std::string file = canonicalFile(mFilename);
		for (AstNodeTypeAlias* alias : aliases) {
			const std::string& name = alias->name();
			if (!checkDeclName(alias, name, "a type alias")) {
				continue;
			}
			AstNodeIdentifier position(name);
			position.setPosition(alias->nameLine(), alias->nameColumn());
			const auto report = [&](const std::string& message) { reportError(&position, message.c_str()); };

			if (!checkNotPlaceholderName(&position, name, "a type alias")) {
				continue;
			}
			// An alias of a struct constructs it, so its name is a word. A module's is used qualified.
			if (!mIsModuleFile && isBuiltInInstruction(name.c_str())) {
				report("'" + name +
						"' is a builtin, and a type alias cannot take its name: as a word it would run the builtin");
				continue;
			}
			if (isBuiltinTypeName(name)) {
				report("'" + name + "' is a built-in type, and a type alias cannot take its name");
				continue;
			}
			// A file can be loaded twice, by a `use` and as a sibling: its copy declares nothing new
			const auto first = mAliasDeclarations.find(name);
			if (first != mAliasDeclarations.end() && first->second.node != alias &&
					(first->second.root == root || first->second.file != file)) {
				report("Duplicate type alias definition: '" + name + "'");
				continue;
			}
			if (mDefinedStructs.count(name)) {
				report("Type alias '" + name + "' conflicts with struct name");
				continue;
			}
			if (const auto cycle = mAliasCycles.find(name); cycle != mAliasCycles.end()) {
				std::string chain;
				for (const std::string& link : cycle->second) {
					chain += link + " -> ";
				}
				// Once for the aliases of a cycle, at the first of them; none names a type
				const std::vector<std::string> links = cycle->second;
				if (!links.empty()) {
					report("Type alias '" + name + "' is circular: " + chain + name);
				}
				for (const std::string& link : links) {
					mAliasCycles[link].clear();
				}
				continue;
			}

			mapTypeNames(alias->targetType(), [&](const std::string& type, bool takesArgs) {
				const bool isStruct = isStructTypeName(type);
				if (isStruct || type == "_") {
					return type;
				}
				const std::string where = " in type alias '" + name + "'";
				if (isBuiltinTypeName(type) || mTypeAliases.count(type)) {
					if (takesArgs) {
						report("'" + type + "'" + where + " takes no type arguments");
					}
				} else if (mDefinedEnums.count(type)) {
					report("'" + type + "'" + where + " is an enum, which is not a type: its values are i64");
				} else if (type.find("::") != std::string::npos) {
					report(invalidTypeMessage(type, where));
				} else {
					const std::string suggestion = findSimilarName(type, mDefinedStructs);
					report("Unknown type '" + type + "'" + where +
							(suggestion.empty() ? "" : "; did you mean '" + suggestion + "'?"));
				}
				return type;
			});
		}
	}

	bool SemanticValidator::reportNonStructAlias(const IAstNode* site, const std::string& name) {
		if (mAliasCycles.count(name)) {
			return true; // reported at its declaration
		}
		std::vector<std::string> visited;
		const size_t colon = name.rfind("::");
		const std::string target = colon == std::string::npos
										   ? resolveTypeAliasChain(name)
										   : moduleAliasTarget(name.substr(0, colon), name.substr(colon + 2), visited);
		if (target == name || isSpelledAsStruct(target)) {
			return false;
		}
		reportError(site, ("'" + name + "' is an alias for '" + target + "', which is not a struct").c_str());
		return true;
	}

	void SemanticValidator::reportPrivateStruct(
			const IAstNode* site, const std::string& moduleName, const std::string& name) {
		reportError(site, ("Struct '" + name + "' in module '" + moduleName +
								  "' is private and cannot be accessed from outside the module. Mark it as "
								  "'pub struct' to export it.")
								  .c_str());
	}

} // namespace Qd
