/**
 * @file type_names.h
 * @brief The built-in type names, in one place.
 *
 * The compiler, the language server, the REPL and quadfmt --uses all need to know which names
 * are types. Each used to keep its own list, and the lists disagreed: `bool` was a type in
 * a struct field and nowhere else, `f32` and `string` only inside `cast<...>`.
 */

#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Qd {

	struct BuiltinType {
		std::string_view name;
		std::string_view description;
	};

	struct BuiltinTypeAlias {
		std::string_view name;
		std::string_view target;
		std::string_view description;
	};

	/// The types a value has on the stack, and `any`, which accepts each of them
	inline constexpr BuiltinType PRIMITIVE_TYPES[] = {
			{"i64", "64-bit signed integer"},
			{"f64", "64-bit floating point"},
			{"d128", "Decimal floating point, 34 digits"},
			{"str", "String"},
			{"ptr", "Pointer"},
			{"any", "Any type, carried with the value"},
	};

	/// Widths for struct fields and memory. On the stack each is an i64: a load extends, a
	/// store truncates.
	inline constexpr BuiltinType SIZED_INT_TYPES[] = {
			{"i32", "32-bit signed integer (field/mem only)"},
			{"i16", "16-bit signed integer (field/mem only)"},
			{"i8", "8-bit signed integer (field/mem only)"},
			{"u64", "64-bit unsigned integer (field/mem only)"},
			{"u32", "32-bit unsigned integer (field/mem only)"},
			{"u16", "16-bit unsigned integer (field/mem only)"},
			{"u8", "8-bit unsigned integer (field/mem only)"},
	};

	/// Names that mean another type wherever a type is written, as a `type` declaration would
	inline constexpr BuiltinTypeAlias BUILTIN_TYPE_ALIASES[] = {
			{"bool", "i64", "Alias for i64: 0 is false, any other value true"},
	};

	inline bool isPrimitiveTypeName(std::string_view name) {
		for (const auto& type : PRIMITIVE_TYPES) {
			if (type.name == name) {
				return true;
			}
		}
		return false;
	}

	inline bool isSizedIntTypeName(std::string_view name) {
		for (const auto& type : SIZED_INT_TYPES) {
			if (type.name == name) {
				return true;
			}
		}
		return false;
	}

	/// The type a built-in alias stands for, or empty when `name` is not one
	inline std::string_view builtinTypeAliasTarget(std::string_view name) {
		for (const auto& alias : BUILTIN_TYPE_ALIASES) {
			if (alias.name == name) {
				return alias.target;
			}
		}
		return {};
	}

	/// Whether `name` is a type with no declaration: a primitive, a sized integer or a built-in alias
	inline bool isBuiltinTypeName(std::string_view name) {
		return isPrimitiveTypeName(name) || isSizedIntTypeName(name) || !builtinTypeAliasTarget(name).empty();
	}

	/// Whether a type is written `?T`: a `T` or `null`. Only the type itself, so neither
	/// `[]?T` nor `Box<?T>` is one
	inline bool isNullableTypeName(std::string_view name) {
		return name.size() > 1 && name.front() == '?';
	}

	/// The `T` of a `?T`, and any other type as it is
	inline std::string withoutNullable(const std::string& name) {
		return isNullableTypeName(name) ? name.substr(1) : name;
	}

	/// `type` with each type name in it replaced by what `replace(name, takesArgs)` gives for it,
	/// wherever it stands: `[]Pt`, `?Pt`, `Box<Pt>`, `fn(p:Pt -- mod::Pt)`. `takesArgs` tells whether
	/// a `<...>` follows the name. A stack variable (`..a`) and a parameter's name are no type names.
	template <typename Replace>
	std::string mapTypeNames(const std::string& type, Replace&& replace) {
		const auto isNameChar = [](char c) {
			return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == ':' || c == '.';
		};
		std::string out;
		for (size_t i = 0; i < type.size();) {
			size_t end = i;
			while (end < type.size() && isNameChar(type[end])) {
				end++;
			}
			if (end == i) {
				out += type[i++];
				continue;
			}
			std::string name = type.substr(i, end - i);
			i = end;
			// `x:T` names a parameter of a function type; `mod::T` is one name
			if (const size_t colon = name.find(':');
					colon != std::string::npos && (colon + 1 == name.size() || name[colon + 1] != ':')) {
				out += name.substr(0, colon + 1);
				name.erase(0, colon + 1);
			}
			const char next = i < type.size() ? type[i] : '\0';
			if (name.empty() || name.front() == '.' || (name == "fn" && next == '(')) {
				out += name;
				continue;
			}
			const std::string target = replace(name, next == '<');
			// `?A` of an alias that is nullable itself is nullable once
			out += !out.empty() && out.back() == '?' ? withoutNullable(target) : target;
		}
		return out;
	}

	/// `type` with every alias in it replaced by the type it names, wherever it stands. A name in
	/// `typeParams` is a type parameter, not the alias, and a qualified name is another module's.
	/// An alias is not expanded within itself, so a cycle ends.
	inline std::string expandTypeAliases(const std::string& type,
			const std::unordered_map<std::string, std::string>& aliases, std::vector<std::string> typeParams = {}) {
		if (aliases.empty()) {
			return type;
		}
		return mapTypeNames(type, [&](const std::string& name, bool) {
			const auto alias = aliases.find(name);
			if (alias == aliases.end() || std::find(typeParams.begin(), typeParams.end(), name) != typeParams.end()) {
				return name;
			}
			typeParams.push_back(name);
			std::string target = expandTypeAliases(alias->second, aliases, typeParams);
			typeParams.pop_back();
			return target;
		});
	}

} // namespace Qd
