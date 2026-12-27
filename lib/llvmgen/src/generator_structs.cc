#include "generator_impl.h"

namespace Qd {

	bool LlvmGenerator::Impl::isKnownStruct(const std::string& typeName) {
		return findStructDefinition(typeName) != nullptr;
	}

	// The type a built-in alias (`bool`) names, any other type as it is. Declared aliases are gone
	// by now (resolveNames, resolveProgramAliases).
	std::string LlvmGenerator::Impl::resolveTypeName(const std::string& typeStr) {
		const std::string_view builtin = builtinTypeAliasTarget(typeStr);
		return builtin.empty() ? typeStr : std::string(builtin);
	}

	LlvmGenerator::Impl::ValueKind LlvmGenerator::Impl::valueKind(const std::string& typeStr) {
		const std::string type = resolveTypeName(typeStr);
		if (type == "i64" || isSizedIntTypeName(type)) {
			return ValueKind::Int;
		}
		if (type == "f64") {
			return ValueKind::Float;
		}
		if (type == "d128") {
			return ValueKind::D128;
		}
		if (type == "str") {
			return ValueKind::Str;
		}
		if (type == "ptr" || isArrayType(type) || isFnType(type) || isKnownStruct(type)) {
			return ValueKind::Ptr;
		}
		return ValueKind::Any;
	}

	bool LlvmGenerator::Impl::nativeSignatureTypes(const std::vector<std::string>& inputs,
			const std::vector<std::string>& outputs, std::vector<NativeParamType>& inputTypes,
			std::vector<NativeParamType>& outputTypes, bool allowPtrInputs) {
		auto nativeType = [this](const std::string& typeStr, NativeParamType& out) {
			if (typeStr.empty()) {
				out = NativeParamType::I64;
				return true;
			}
			switch (valueKind(typeStr)) {
			case ValueKind::Int:
				out = NativeParamType::I64;
				return true;
			case ValueKind::Float:
				out = NativeParamType::F64;
				return true;
			default:
				return false;
			}
		};
		inputTypes.clear();
		for (const std::string& typeStr : inputs) {
			NativeParamType type;
			// A plain `ptr` only: a struct or an array is counted, and read by words native code
			// does not have
			if (allowPtrInputs && resolveTypeName(typeStr) == "ptr") {
				inputTypes.push_back(NativeParamType::PTR);
				continue;
			}
			if (allowPtrInputs && resolveTypeName(typeStr) == "str") {
				inputTypes.push_back(NativeParamType::STR);
				continue;
			}
			if (!nativeType(typeStr, type)) {
				return false;
			}
			inputTypes.push_back(type);
		}
		outputTypes.clear();
		for (const std::string& typeStr : outputs) {
			NativeParamType type;
			if (!nativeType(typeStr, type)) {
				return false;
			}
			outputTypes.push_back(type);
		}
		return true;
	}

	llvm::Type* LlvmGenerator::Impl::nativeValueType(NativeParamType type) {
		return type == NativeParamType::F64 ? builder->getDoubleTy() : int64Ty;
	}

	llvm::Type* LlvmGenerator::Impl::nativeReturnType(const std::vector<NativeParamType>& outputTypes) {
		if (outputTypes.empty()) {
			return builder->getVoidTy();
		}
		if (outputTypes.size() == 1) {
			return nativeValueType(outputTypes[0]);
		}
		std::vector<llvm::Type*> fields;
		for (NativeParamType type : outputTypes) {
			fields.push_back(nativeValueType(type));
		}
		return llvm::StructType::get(*context, fields);
	}

	std::vector<llvm::Value*> LlvmGenerator::Impl::nativeResults(llvm::Value* result, size_t outputCount) {
		if (outputCount == 1) {
			return {result};
		}
		std::vector<llvm::Value*> values;
		for (size_t i = 0; i < outputCount; i++) {
			values.push_back(builder->CreateExtractValue(result, {static_cast<unsigned>(i)}, "native_result"));
		}
		return values;
	}

	llvm::Value* LlvmGenerator::Impl::asNativeType(llvm::Value* value, NativeParamType type) {
		if (type == NativeParamType::F64 && value->getType()->isIntegerTy()) {
			return builder->CreateSIToFP(value, builder->getDoubleTy(), "native_f");
		}
		if (type == NativeParamType::I64 && value->getType()->isDoubleTy()) {
			return builder->CreateFPToSI(value, int64Ty, "native_i");
		}
		return value;
	}

	void LlvmGenerator::Impl::storeNativeResults(const NativeFuncInfo& info) {
		if (!nativeReturnAlloca || compileTimeStack.size() < info.outputCount) {
			return;
		}
		const size_t base = compileTimeStack.size() - info.outputCount;
		if (info.outputCount == 1) {
			builder->CreateStore(asNativeType(compileTimeStack[base], info.outputTypes[0]), nativeReturnAlloca);
			return;
		}
		llvm::Type* retTy = nativeReturnAlloca->getAllocatedType();
		for (size_t i = 0; i < info.outputCount; i++) {
			builder->CreateStore(asNativeType(compileTimeStack[base + i], info.outputTypes[i]),
					builder->CreateStructGEP(retTy, nativeReturnAlloca, static_cast<unsigned>(i), "retval_field"));
		}
	}

	bool isFnType(const std::string& typeStr) {
		return typeStr.size() > 3 && typeStr[0] == 'f' && typeStr[1] == 'n' && typeStr[2] == '(';
	}

	bool isArrayType(const std::string& typeStr) {
		return typeStr.size() > 2 && typeStr[0] == '[' && typeStr[1] == ']';
	}

	bool looksLikeStructType(const std::string& typeStr) {
		if (typeStr.empty()) {
			return false;
		}
		// Check for qualified name (module::StructName)
		size_t colonPos = typeStr.find("::");
		if (colonPos != std::string::npos) {
			std::string structPart = typeStr.substr(colonPos + 2);
			return !structPart.empty() && std::isupper(structPart[0]);
		}
		// Unqualified name - check first character
		return std::isupper(typeStr[0]);
	}

	size_t LlvmGenerator::Impl::getTypeSize(const std::string& typeName) {
		if (typeName == "i64" || typeName == "u64" || typeName == "f64") {
			return 8;
		} else if (typeName == "i32" || typeName == "u32" || typeName == "f32") {
			return 4;
		} else if (typeName == "i16" || typeName == "u16") {
			return 2;
		} else if (typeName == "i8" || typeName == "u8") {
			return 1;
		} else if (typeName == "d128") {
			return 16; // Held in the struct, as in a stack slot
		} else if (typeName == "str" || isNullableTypeName(typeName)) {
			return 8; // Pointer size
		} else if (looksLikeStructType(typeName) && isKnownStruct(typeName)) {
			// Struct-typed field - stored as pointer, not inline
			return 8; // Pointer size
		}
		return 8; // Default to pointer size (also handles type parameters like T, U)
	}

	void LlvmGenerator::Impl::processStructDeclaration(
			AstNodeStructDeclaration* structDecl, const std::string& moduleName) {
		StructLayout layout;
		// Use qualified name for module structs to avoid collisions
		if (!moduleName.empty()) {
			layout.name = moduleName + "::" + structDecl->name();
		} else {
			layout.name = structDecl->name();
		}
		layout.isPublic = structDecl->isPublic();
		layout.isPacked = structDecl->isPacked();
		layout.totalSize = 0;

		// Calculate field offsets.
		// Default (un-packed) layout rounds each field up to an 8-byte slot —
		// a single fixed alignment that handles pointers, i64, and f64 uniformly
		// without needing per-type natural alignment. For `packed struct`, fields
		// are laid out back-to-back at their exact size, matching C's
		// __attribute__((packed)) and `#pragma pack(1)`. This is required for
		// parsing on-disk binary formats like WAD files.
		for (const auto& field : structDecl->fields()) {
			FieldInfo fieldInfo;
			fieldInfo.name = field->name();
			// Resolve the built-in type aliases (`bool`)
			const std::string resolvedType = resolveTypeName(field->typeName());
			fieldInfo.typeName = resolvedType;
			fieldInfo.offset = layout.totalSize;
			fieldInfo.size = getTypeSize(resolvedType);

			// Check if this field is a type parameter (generic field)
			if (structDecl->isGeneric()) {
				for (const auto& tp : structDecl->typeParams()) {
					if (field->typeName() == tp) {
						fieldInfo.isTypeParam = true;
						fieldInfo.size = kTypeParamFieldSize; // a slot's two value words, then the type tag
						break;
					}
				}
			}

			// Copy default value nodes (we don't own them, just reference)
			if (field->hasDefaultValue()) {
				for (const auto& node : field->defaultValue()) {
					fieldInfo.defaultValue.push_back(node.get());
				}
				fieldInfo.defaultCast = field->defaultCast();
			}

			// Add field to layout
			layout.fields.push_back(fieldInfo);

			layout.totalSize += fieldInfo.size;
			if (!layout.isPacked && layout.totalSize % 8 != 0) {
				layout.totalSize = (layout.totalSize + 7) & ~static_cast<size_t>(7);
			}
		}

		// Store struct definition
		structDefinitions[layout.name] = layout;
	}

	const LlvmGenerator::Impl::StructLayout* LlvmGenerator::Impl::findStructDefinition(
			const std::string& typeName) const {
		// A generic struct has one layout, under its bare name, whatever its type arguments are
		const std::string structName = typeName.substr(0, typeName.find('<'));

		// If the name is already qualified (contains "::"), try direct lookup first
		if (structName.find("::") != std::string::npos) {
			auto it = structDefinitions.find(structName);
			if (it != structDefinitions.end()) {
				return &it->second;
			}
			return nullptr; // Qualified name not found
		}

		// Unqualified name - if we're in a module context, first try with module prefix
		// This ensures module's own structs are found before local (main file) structs
		if (!currentModuleName.empty()) {
			std::string qualifiedName = currentModuleName + "::" + structName;
			auto qualIt = structDefinitions.find(qualifiedName);
			if (qualIt != structDefinitions.end()) {
				return &qualIt->second;
			}
		}

		// Try direct lookup (for local/main file structs)
		auto it = structDefinitions.find(structName);
		if (it != structDefinitions.end()) {
			return &it->second;
		}

		// Fallback: search all modules for this unqualified struct name
		for (const auto& pair : structDefinitions) {
			size_t colonPos = pair.first.find("::");
			if (colonPos != std::string::npos) {
				std::string unqualified = pair.first.substr(colonPos + 2);
				if (unqualified == structName) {
					return &pair.second;
				}
			}
		}

		return nullptr;
	}

	// Hand back the reference a value of this declared type holds: a function value is a struct,
	// a `ptr` is raw memory and holds none
	void LlvmGenerator::Impl::releaseOfType(llvm::Value* value, const std::string& typeName) {
		if (typeName == "str") {
			builder->CreateCall(qdStringReleaseFn, {value});
		} else if (isArrayType(typeName)) {
			builder->CreateCall(releaseArrayFn, {value});
		} else if (holdsStruct(typeName) || isFnType(typeName)) {
			builder->CreateCall(releaseStructFn, {value});
		}
		// Anything else is raw memory and holds no reference
	}

	// Push a pointer of this declared type with a reference of its own, tagged with its kind
	void LlvmGenerator::Impl::retainAndPushOfType(llvm::Value* ctx, llvm::Value* value, const std::string& typeName) {
		if (isArrayType(typeName)) {
			builder->CreateCall(retainArrayFn, {value});
			builder->CreateCall(pushArrayFn, {ctx, value});
		} else if (holdsStruct(typeName) || isFnType(typeName)) {
			builder->CreateCall(retainStructFn, {value});
			builder->CreateCall(pushStructFn, {ctx, value});
		} else {
			builder->CreateCall(pushRawFn, {ctx, value}); // raw memory: nothing counted
		}
	}

	// Whether a field or value of this type holds a struct: `T` or `?T` of a known struct
	// -- through an alias, and for a generic one whatever its type arguments are
	bool LlvmGenerator::Impl::holdsStruct(const std::string& typeName) {
		std::string base = resolveTypeName(withoutNullable(resolveTypeName(typeName)));
		if (const size_t open = base.find('<'); open != std::string::npos) {
			base.resize(open);
		}
		return looksLikeStructType(base) && isKnownStruct(base);
	}

	void LlvmGenerator::Impl::generateStructDestructors() {
		// Destructor function type: void (*)(void*)
		auto destructorFnTy = llvm::FunctionType::get(builder->getVoidTy(), {ptrTy}, false);

		for (const auto& [structName, layout] : structDefinitions) {
			// Check if this struct has any fields that need cleanup
			bool needsDestructor = false;
			for (const auto& field : layout.fields) {
				if (field.typeName == "str" || field.isTypeParam || isArrayType(field.typeName) ||
						isFnType(field.typeName) || holdsStruct(field.typeName)) {
					needsDestructor = true;
					break;
				}
			}

			if (!needsDestructor) {
				// No destructor needed - allocateStruct passes nullptr
				structDestructors[structName] = nullptr;
				continue;
			}

			// Generate destructor function
			std::string dtorName = "__qd_dtor_" + structName;
			auto dtorFn = llvm::Function::Create(destructorFnTy, llvm::Function::InternalLinkage, dtorName, *module);

			// Save current insertion point
			auto savedBlock = builder->GetInsertBlock();
			auto savedPoint = builder->GetInsertPoint();

			// Create entry block for destructor
			auto entryBlock = llvm::BasicBlock::Create(*context, "entry", dtorFn);
			builder->SetInsertPoint(entryBlock);

			// Get struct pointer argument
			llvm::Value* structPtr = dtorFn->getArg(0);

			// Release nested struct fields first (call qd_struct_release)
			for (const auto& field : layout.fields) {
				// A function value is a counted struct as well
				if (holdsStruct(field.typeName) || isFnType(field.typeName)) {
					// Nested struct field
					auto fieldOffset = builder->getInt64(field.offset);
					auto fieldBytePtr =
							builder->CreateGEP(builder->getInt8Ty(), structPtr, fieldOffset, "nested_field_ptr");
					llvm::Value* nestedStructPtr = builder->CreateLoad(ptrTy, fieldBytePtr, "nested_struct_ptr");
					builder->CreateCall(releaseStructFn, {nestedStructPtr});
				}
			}

			// Release string fields
			for (const auto& field : layout.fields) {
				if (field.typeName == "str") {
					auto fieldOffset = builder->getInt64(field.offset);
					auto fieldBytePtr =
							builder->CreateGEP(builder->getInt8Ty(), structPtr, fieldOffset, "str_field_ptr");
					llvm::Value* stringPtr = builder->CreateLoad(ptrTy, fieldBytePtr, "string_ptr");
					builder->CreateCall(qdStringReleaseFn, {stringPtr});
				}
			}

			// Release array fields. An array field owns a reference the same way a str field
			// does -- construction moves the one the stack held into the slot, and storeFieldValue
			// hands back the one an overwritten slot held -- so the struct's last reference has to
			// hand back what the slot still holds, or the qd_array_t and its buffer outlive it.
			for (const auto& field : layout.fields) {
				if (isArrayType(field.typeName)) {
					auto fieldOffset = builder->getInt64(field.offset);
					auto fieldBytePtr =
							builder->CreateGEP(builder->getInt8Ty(), structPtr, fieldOffset, "array_field_ptr");
					llvm::Value* arrayPtr = builder->CreateLoad(ptrTy, fieldBytePtr, "array_ptr");
					builder->CreateCall(releaseArrayFn, {arrayPtr});
				}
			}

			// A generic field is a whole stack slot -- value, type and pointer kind -- so it is given
			// back as one, whatever it holds. Only strings used to be, so a struct in a `Box<T>`
			// lost a reference on every read and was freed while the box still held it.
			for (const auto& field : layout.fields) {
				if (field.isTypeParam) {
					auto fieldSlot = builder->CreateGEP(
							builder->getInt8Ty(), structPtr, builder->getInt64(field.offset), "typeparam_slot");
					builder->CreateCall(releaseSlotFn, {fieldSlot});
				}
			}

			builder->CreateRetVoid();

			// Restore insertion point
			if (savedBlock) {
				builder->SetInsertPoint(savedBlock, savedPoint);
			}

			structDestructors[structName] = dtorFn;
		}
	}

	// The cloner for a struct type as the validator spells it, which is not always the key the
	// map uses: a type argument list (`Box<str>`) names the same layout as the bare `Box`,
	// because a generic struct has one layout with a tagged slot per parameter, and an
	// unqualified name may belong to a module. Resolution follows findStructDefinition.
	llvm::Function* LlvmGenerator::Impl::findStructCloner(const std::string& structName) const {
		const std::string base = structName.substr(0, structName.find('<'));
		auto direct = structCloners.find(base);
		if (direct != structCloners.end()) {
			return direct->second;
		}
		if (base.find("::") != std::string::npos) {
			return nullptr; // a qualified name names exactly one struct
		}
		if (!currentModuleName.empty()) {
			auto qualified = structCloners.find(currentModuleName + "::" + base);
			if (qualified != structCloners.end()) {
				return qualified->second;
			}
		}
		for (const auto& entry : structCloners) {
			size_t colonPos = entry.first.find("::");
			if (colonPos != std::string::npos && entry.first.substr(colonPos + 2) == base) {
				return entry.second;
			}
		}
		return nullptr;
	}

	llvm::Value* LlvmGenerator::Impl::allocateStruct(const StructLayout& layout, const char* name) {
		llvm::Value* destructor = llvm::ConstantPointerNull::get(ptrTy);
		if (auto it = structDestructors.find(layout.name); it != structDestructors.end() && it->second != nullptr) {
			destructor = it->second;
		}
		return builder->CreateCall(qdStructAllocFn,
				{builder->getInt64(layout.totalSize), destructor, getOrCreateGlobalString(layout.name)}, name);
	}

	// The shallow copy `clone` calls: a fresh heap struct of the same type, the bytes copied, and
	// one reference taken for every field that holds one. It is the destructor read backwards --
	// the same field walk, retain where that releases -- which is what keeps the two in step when
	// a field kind is added.
	//
	// Shallow is the whole contract: what a field points to is shared, not copied. A `str` field
	// makes that invisible, because a string is immutable and a shared one cannot be told from a
	// copy. An array or a nested struct field is visibly shared, and deliberately so -- a struct
	// is a mutable reference in this language (R21), so a field holding one behaves on `clone`
	// exactly as `a -> b` does.
	void LlvmGenerator::Impl::generateStructCloners() {
		// void* __qd_clone_<S>(void* src)
		auto clonerFnTy = llvm::FunctionType::get(ptrTy, {ptrTy}, false);

		for (const auto& [structName, layout] : structDefinitions) {
			std::string clonerName = "__qd_clone_" + structName;
			auto clonerFn = llvm::Function::Create(clonerFnTy, llvm::Function::InternalLinkage, clonerName, *module);

			auto savedBlock = builder->GetInsertBlock();
			auto savedPoint = builder->GetInsertPoint();

			auto entryBlock = llvm::BasicBlock::Create(*context, "entry", clonerFn);
			builder->SetInsertPoint(entryBlock);

			llvm::Value* src = clonerFn->getArg(0);

			// Always heap, never the stack allocation generateStructConstruction can use: the copy
			// is a value the caller binds and may return, and it carries the same destructor as
			// the original so the references taken below are handed back.
			llvm::Value* dst = allocateStruct(layout, "clone_ptr");

			builder->CreateMemCpy(
					dst, llvm::MaybeAlign(8), src, llvm::MaybeAlign(8), builder->getInt64(layout.totalSize));

			// One reference per field that holds one, in the same order the destructor hands them
			// back. Without this the copy and the original share a field whose count says one
			// owner, and whichever dies first takes it with it.
			for (const auto& field : layout.fields) {
				auto fieldPtr = [&](const char* name) {
					return builder->CreateGEP(builder->getInt8Ty(), dst, builder->getInt64(field.offset), name);
				};
				if (holdsStruct(field.typeName) || isFnType(field.typeName)) {
					llvm::Value* nested = builder->CreateLoad(ptrTy, fieldPtr("nested_field_ptr"), "nested_struct_ptr");
					builder->CreateCall(retainStructFn, {nested});
				} else if (field.typeName == "str") {
					llvm::Value* str = builder->CreateLoad(ptrTy, fieldPtr("str_field_ptr"), "string_ptr");
					builder->CreateCall(qdStringRetainFn, {str});
				} else if (isArrayType(field.typeName)) {
					llvm::Value* arr = builder->CreateLoad(ptrTy, fieldPtr("array_field_ptr"), "array_ptr");
					builder->CreateCall(retainArrayFn, {arr});
				} else if (field.isTypeParam) {
					// A generic field is a whole stack slot: one more reference to what it holds
					builder->CreateCall(retainSlotFn, {fieldPtr("typeparam_slot")});
				}
			}

			builder->CreateRet(dst);

			if (savedBlock) {
				builder->SetInsertPoint(savedBlock, savedPoint);
			}
			structCloners[structName] = clonerFn;
		}
	}

	// Move the value in a stack slot into a struct field, in the field's own representation. The
	// reference the slot holds goes with it. `releaseOld` hands back the one the field held, for a
	// store over a live field; a field under construction holds nothing yet.
	void LlvmGenerator::Impl::storeFieldValue(
			const FieldInfo& field, llvm::Value* slot, llvm::Value* fieldPtr, bool releaseOld) {
		const std::string& type = field.typeName;
		llvm::Value* valuePtr = builder->CreateStructGEP(stackElementTy, slot, 0, "value_ptr");

		// A slot holds every integer as an i64, cut here to the field's width
		auto storeTruncated = [&](llvm::Type* intTy, const char* name) {
			llvm::Value* intValue = builder->CreateLoad(int64Ty, valuePtr, "int_val");
			builder->CreateStore(builder->CreateTrunc(intValue, intTy, name), fieldPtr);
		};

		if (type == "f64") {
			llvm::Value* floatValue = builder->CreateLoad(builder->getDoubleTy(), valuePtr, "float_val");
			builder->CreateStore(floatValue, fieldPtr);
		} else if (type == "i64" || type == "u64") {
			llvm::Value* intValue = builder->CreateLoad(int64Ty, valuePtr, "int_val");
			builder->CreateStore(intValue, fieldPtr);
		} else if (type == "i32" || type == "u32") {
			storeTruncated(int32Ty, "int32_val");
		} else if (type == "i16" || type == "u16") {
			storeTruncated(builder->getInt16Ty(), "int16_val");
		} else if (type == "i8" || type == "u8") {
			storeTruncated(builder->getInt8Ty(), "int8_val");
		} else if (type == "d128") {
			storeSlotValue(loadSlotValue(valuePtr, "d128_val"), fieldPtr);
		} else if (type == "ptr" || type == "str" || isNullableTypeName(type) || isArrayType(type) || isFnType(type) ||
				   holdsStruct(type)) {
			llvm::Value* ptrValue = builder->CreateLoad(ptrTy, valuePtr, "ptr_val");
			// Without the release, a list whose tail pointer moved on leaked every node it had
			// pointed at. Read before the store, release after it, so old == new nets out to no
			// change. The release calls are safe on null and on a pointer that is not refcounted.
			llvm::Value* oldValue = releaseOld ? builder->CreateLoad(ptrTy, fieldPtr, "old_field_val") : nullptr;
			builder->CreateStore(ptrValue, fieldPtr);
			if (releaseOld) {
				releaseOfType(oldValue, type);
			}
		} else if (field.isTypeParam) {
			// A generic field holds the whole slot, its reference moved in with it
			if (releaseOld) {
				builder->CreateCall(releaseSlotFn, {fieldPtr});
			}
			builder->CreateMemCpy(fieldPtr, llvm::MaybeAlign(8), slot, llvm::MaybeAlign(8), kSlotSize);
		} else {
			// Unknown type - treat as i64
			llvm::Value* intValue = builder->CreateLoad(int64Ty, valuePtr, "generic_val");
			builder->CreateStore(intValue, fieldPtr);
		}
	}

	void LlvmGenerator::Impl::generateStructConstruction(const std::string& structName, llvm::Value* ctx) {
		const StructLayout* layoutPtr = findStructDefinition(structName);
		if (layoutPtr == nullptr) {
			std::cerr << "quadc: error: internal: Unknown struct type: " << structName << std::endl;
			compilationFailed = true;
			return;
		}

		const StructLayout& layout = *layoutPtr;

		// Always on the heap and refcounted: a struct on the stack is not registered, so
		// qd_struct_release cannot release its string fields, and it leaked them
		llvm::Value* structPtr = allocateStruct(layout, "struct_ptr");

		// Pop values from stack in reverse order and write to struct fields
		for (auto fieldIt = layout.fields.rbegin(); fieldIt != layout.fields.rend(); ++fieldIt) {
			const FieldInfo& field = *fieldIt;

			// Calculate field pointer
			auto fieldOffset = builder->getInt64(field.offset);
			auto bytePtr = builder->CreateGEP(builder->getInt8Ty(), structPtr, fieldOffset, "field_byte_ptr");

			// Pop value from stack
			llvm::Value* stackPtr = builder->CreateStructGEP(contextStructTy, ctx, 0, "st_ptr");
			llvm::Value* st = builder->CreateLoad(ptrTy, stackPtr, "st");

			// Get stack size
			llvm::Value* sizePtr = builder->CreateStructGEP(stackStructTy, st, 2, "size_ptr");
			llvm::Value* size = builder->CreateLoad(int64Ty, sizePtr, "size");

			// Decrement size
			llvm::Value* newSize = builder->CreateSub(size, builder->getInt64(1), "new_size");
			builder->CreateStore(newSize, sizePtr);

			// Get element pointer
			llvm::Value* dataPtr = builder->CreateStructGEP(stackStructTy, st, 0, "data_ptr");
			llvm::Value* data = builder->CreateLoad(ptrTy, dataPtr, "data");
			llvm::Value* elemPtr = builder->CreateGEP(stackElementTy, data, newSize, "elem_ptr");

			storeFieldValue(field, elemPtr, bytePtr, false);
		}

		// Push struct pointer onto stack
		builder->CreateCall(pushStructFn, {ctx, structPtr});

		// Track that we just constructed this struct type
		lastStructConstructed = structName;
	}

	// The field `fieldName` of `structTypeName`, or of the only struct that declares it when the
	// type is not known. `op` is the operator being compiled, `<<` or `>>`, for the message. A
	// field that is unknown or ambiguous is reported, fails the compilation and gives nullptr.
	const LlvmGenerator::Impl::FieldInfo* LlvmGenerator::Impl::resolveField(
			const std::string& structTypeName, const std::string& fieldName, const char* op, std::string& owner) {
		// Look up field in the specific struct type (use findStructDefinition for proper module handling)
		if (!structTypeName.empty()) {
			const StructLayout* layoutPtr = findStructDefinition(structTypeName);
			if (layoutPtr != nullptr) {
				for (const auto& field : layoutPtr->fields) {
					if (field.name == fieldName) {
						owner = layoutPtr->name;
						return &field;
					}
				}
			}
		}

		// Fallback: search all struct types if we don't know the type
		const FieldInfo* matchingField = nullptr;
		int matchCount = 0;
		std::string selectedStruct;
		for (const auto& pair : structDefinitions) {
			for (const auto& field : pair.second.fields) {
				if (field.name == fieldName) {
					if (!matchingField) {
						matchingField = &field;
						selectedStruct = pair.first;
					}
					matchCount++;
					break;
				}
			}
		}

		// Both errors give up without emitting the access, so the build has to fail: printing to
		// stderr and carrying on produced a binary with a field access missing from it and an
		// exit status that said everything was fine.
		if (!matchingField) {
			std::cerr << "Error: Unknown field '" << op << fieldName << "'" << std::endl;
			compilationFailed = true;
			return nullptr;
		}

		// The fallback picks whichever struct comes first in the map, so it is only
		// answerable when exactly one declares the field. With more than one it is a coin
		// toss decided by map order, and it computes the offset from the wrong layout
		// without saying so -- `b <<x` in a method on `Bbb` read `Aaa`'s `x` and returned
		// the value of `Bbb`'s `y`. Say so instead, whether or not a type was known: a
		// known one that reached here is a type that resolved to nothing, which is no more
		// information than none.
		if (matchCount > 1) {
			std::cerr << "Error: ambiguous field '" << op << fieldName << "' found in " << matchCount << " structs";
			if (!structTypeName.empty()) {
				std::cerr << " and '" << structTypeName << "' names no struct that is known here";
			}
			std::cerr << ". Declare the value with its struct type, e.g. a parameter 'v:" << selectedStruct << "'"
					  << std::endl;
			compilationFailed = true;
			return nullptr;
		}

		owner = selectedStruct;
		return matchingField;
	}

	// The field is read or written through the slot's pointer, which a value of unknown type need
	// not hold, nor need it be a `structName`. `op` is the access as the message names it, `<<x`.
	void LlvmGenerator::Impl::checkStructOperand(
			uint64_t depth, const std::string& structName, const std::string& op, llvm::Value* ctx) {
		llvm::Function* checkFn = declareRuntimeFunction(
				"qd_check_struct", llvm::FunctionType::get(execResultTy, {contextPtrTy, int64Ty, ptrTy, ptrTy}, false));
		builder->CreateCall(checkFn,
				{ctx, builder->getInt64(depth), getOrCreateGlobalString(structName), getOrCreateGlobalString(op)});
	}

	void LlvmGenerator::Impl::generateFieldAccess(AstNodeFieldAccess* fieldAccess, llvm::Value* ctx) {
		const std::string& fieldName = fieldAccess->fieldName();

		// `<<field` reads the struct on top of the stack, whatever put it there. Its type is
		// the hint the producer left: a chained `<<` sets lastFieldAccessResultType; a local, a
		// captured variable, a call, a construction and `as` set lastStructConstructed.
		std::string structTypeName;
		if (!lastFieldAccessResultType.empty()) {
			structTypeName = lastFieldAccessResultType;
		} else if (!lastStructConstructed.empty()) {
			structTypeName = lastStructConstructed;
			lastStructConstructed.clear(); // Consume it
		}
		// What the validator knew beats a hint, when it names a struct known here
		if (!fieldAccess->structType().empty() && findStructDefinition(fieldAccess->structType())) {
			structTypeName = fieldAccess->structType();
		}

		std::string owner;
		const FieldInfo* matchingField = resolveField(structTypeName, fieldName, "<<", owner);
		if (matchingField == nullptr) {
			return;
		}
		if (fieldAccess->checksOperand()) {
			checkStructOperand(0, owner, "<<" + fieldName, ctx);
		}

		// Pop the struct pointer from the stack
		llvm::Value* stackPtrPtr = builder->CreateStructGEP(contextStructTy, ctx, 0, "stack_ptr");
		llvm::Value* stackPtr = builder->CreateLoad(ptrTy, stackPtrPtr, "stack");
		llvm::Value* tempElem = createEntryAlloca(stackElementTy, "temp_elem");
		builder->CreateCall(stackPopFn, {stackPtr, tempElem});
		llvm::Value* valuePtr = builder->CreateStructGEP(stackElementTy, tempElem, 0, "value_ptr");
		llvm::Value* structPtr = builder->CreateLoad(ptrTy, valuePtr, "struct_ptr");

		// The struct pointer was retained when pushed to stack, needs release after access
		bool needsReleaseAfterAccess = true;

		// Calculate field offset
		auto fieldOffset = builder->getInt64(matchingField->offset);
		auto bytePtr = builder->CreateGEP(builder->getInt8Ty(), structPtr, fieldOffset, "field_byte_ptr");

		// Load value from field based on type and update lastFieldAccessResultType for chaining
		if (matchingField->typeName == "f64") {
			llvm::Value* floatValue = builder->CreateLoad(builder->getDoubleTy(), bytePtr, "field_value");
			builder->CreateCall(pushFloatFn, {ctx, floatValue});
			lastFieldAccessResultType.clear(); // Not a struct type
		} else if (matchingField->typeName == "i64" || matchingField->typeName == "u64") {
			llvm::Value* intValue = builder->CreateLoad(int64Ty, bytePtr, "field_value");
			builder->CreateCall(pushIntFn, {ctx, intValue});
			lastFieldAccessResultType.clear(); // Not a struct type
		} else if (matchingField->typeName == "i32") {
			// Load i32, sign-extend to i64 for the stack
			llvm::Value* int32Value = builder->CreateLoad(int32Ty, bytePtr, "field_value_i32");
			llvm::Value* intValue = builder->CreateSExt(int32Value, int64Ty, "field_value");
			builder->CreateCall(pushIntFn, {ctx, intValue});
			lastFieldAccessResultType.clear(); // Not a struct type
		} else if (matchingField->typeName == "u32") {
			llvm::Value* int32Value = builder->CreateLoad(int32Ty, bytePtr, "field_value_u32");
			llvm::Value* intValue = builder->CreateZExt(int32Value, int64Ty, "field_value");
			builder->CreateCall(pushIntFn, {ctx, intValue});
			lastFieldAccessResultType.clear();
		} else if (matchingField->typeName == "i16") {
			llvm::Value* int16Value = builder->CreateLoad(builder->getInt16Ty(), bytePtr, "field_value_i16");
			llvm::Value* intValue = builder->CreateSExt(int16Value, int64Ty, "field_value");
			builder->CreateCall(pushIntFn, {ctx, intValue});
			lastFieldAccessResultType.clear();
		} else if (matchingField->typeName == "u16") {
			llvm::Value* int16Value = builder->CreateLoad(builder->getInt16Ty(), bytePtr, "field_value_u16");
			llvm::Value* intValue = builder->CreateZExt(int16Value, int64Ty, "field_value");
			builder->CreateCall(pushIntFn, {ctx, intValue});
			lastFieldAccessResultType.clear();
		} else if (matchingField->typeName == "i8") {
			llvm::Value* int8Value = builder->CreateLoad(builder->getInt8Ty(), bytePtr, "field_value_i8");
			llvm::Value* intValue = builder->CreateSExt(int8Value, int64Ty, "field_value");
			builder->CreateCall(pushIntFn, {ctx, intValue});
			lastFieldAccessResultType.clear();
		} else if (matchingField->typeName == "u8") {
			llvm::Value* int8Value = builder->CreateLoad(builder->getInt8Ty(), bytePtr, "field_value_u8");
			llvm::Value* intValue = builder->CreateZExt(int8Value, int64Ty, "field_value");
			builder->CreateCall(pushIntFn, {ctx, intValue});
			lastFieldAccessResultType.clear();
		} else if (matchingField->typeName == "str") {
			llvm::Value* fieldPtr = bytePtr;
			llvm::Value* ptrValue = builder->CreateLoad(ptrTy, fieldPtr, "field_value");
			builder->CreateCall(pushStrRefFn, {ctx, ptrValue});
			lastFieldAccessResultType.clear(); // Not a struct type
		} else if (matchingField->typeName == "d128") {
			pushD128At(ctx, bytePtr, "field_value");
			lastFieldAccessResultType.clear();
		} else if (matchingField->typeName == "ptr" || isNullableTypeName(matchingField->typeName) ||
				   isArrayType(matchingField->typeName) || isFnType(matchingField->typeName)) {
			// A raw `ptr`, a `?T`, an array or a function value
			llvm::Value* fieldPtr = bytePtr;
			llvm::Value* ptrValue = builder->CreateLoad(ptrTy, fieldPtr, "field_value");
			// A `?T` holds a struct, and the value read out of it can take a method or a
			// chained `<<` exactly as a `T` field's can -- only the name was missing, so
			// `node <<next -> c  c … method` resolved to a builtin of that name, or to
			// nothing at all, and `as T` was the only way to say what the field already said.
			std::string heldType;
			if (isNullableTypeName(matchingField->typeName)) {
				heldType = withoutNullable(matchingField->typeName);
			}
			const bool holdsNullable = !heldType.empty() && isKnownStruct(heldType);
			// Retained before the push, since what is read may be released after use. A `?T` of a
			// struct is pushed as one: pushed as an unknown pointer, every copy and release of it
			// asked the registries what it was.
			if (isArrayType(matchingField->typeName)) {
				builder->CreateCall(retainArrayFn, {ptrValue});
				builder->CreateCall(pushArrayFn, {ctx, ptrValue});
			} else if (holdsNullable) {
				builder->CreateCall(retainStructFn, {ptrValue});
				builder->CreateCall(pushStructFn, {ctx, ptrValue});
			} else {
				retainAndPushOfType(ctx, ptrValue, matchingField->typeName);
			}
			if (holdsNullable) {
				lastFieldAccessResultType = heldType;
			} else {
				lastFieldAccessResultType.clear(); // Raw pointer/array, not a known struct type
			}
		} else if (holdsStruct(matchingField->typeName)) {
			// Struct-typed field - stored as pointer, push as PTR
			llvm::Value* fieldPtr = bytePtr;
			llvm::Value* ptrValue = builder->CreateLoad(ptrTy, fieldPtr, "field_value");
			// Retain the struct pointer before pushing
			builder->CreateCall(retainStructFn, {ptrValue});
			builder->CreateCall(pushStructFn, {ctx, ptrValue});
			// Track the struct type for chained field access, by the name its layout has: an alias
			// can bring type arguments here (`Box<str>`), and the layout is the bare `Box`
			lastFieldAccessResultType = matchingField->typeName.substr(0, matchingField->typeName.find('<'));
		} else if (matchingField->isTypeParam) {
			// A generic field is a whole stack slot: pushed as one, with its own reference
			builder->CreateCall(pushSlotFn, {ctx, bytePtr});
			lastFieldAccessResultType.clear();
		} else {
			// Unknown type - treat as i64 value
			llvm::Value* fieldPtr = bytePtr;
			llvm::Value* intValue = builder->CreateLoad(int64Ty, fieldPtr, "field_value");
			builder->CreateCall(pushIntFn, {ctx, intValue});
			lastFieldAccessResultType.clear();
		}

		// Release the struct pointer if it was popped from stack (was retained when pushed)
		if (needsReleaseAfterAccess) {
			builder->CreateCall(releaseSlotFn, {tempElem});
		}
	}

	void LlvmGenerator::Impl::generateFieldSet(AstNodeFieldSet* fieldSet, llvm::Value* ctx) {
		const std::string& fieldName = fieldSet->fieldName();
		llvm::Value* structPtr = nullptr;
		std::string structTypeName;

		// Stack-based field set: stack has [struct, value] (value on top)
		// Pop value first, then pop struct, set field, push struct back

		// Determine struct type from context, and from what the validator knew when it names a
		// struct known here
		if (!lastFieldAccessResultType.empty()) {
			structTypeName = lastFieldAccessResultType;
		} else if (!lastStructConstructed.empty()) {
			structTypeName = lastStructConstructed;
		}
		if (!fieldSet->structType().empty() && findStructDefinition(fieldSet->structType())) {
			structTypeName = fieldSet->structType();
		}

		std::string owner;
		const FieldInfo* matchingField = resolveField(structTypeName, fieldName, ">>", owner);
		if (matchingField == nullptr) {
			return;
		}
		if (fieldSet->checksOperand()) {
			checkStructOperand(1, owner, ">>" + fieldName, ctx);
		}

		// Into the field's own representation before it is stored
		if (fieldSet->cast() != CastDirection::NONE) {
			generateCastInstructions({fieldSet->cast()}, ">>" + fieldName, false, ctx);
		}

		// Pop value from stack into temp
		llvm::Value* stackPtrPtr = builder->CreateStructGEP(contextStructTy, ctx, 0, "stack_ptr");
		llvm::Value* stackPtrVal = builder->CreateLoad(ptrTy, stackPtrPtr, "stack");

		llvm::Value* valueTempElem = createEntryAlloca(stackElementTy, "value_temp_elem");
		builder->CreateCall(stackPopFn, {stackPtrVal, valueTempElem});

		// Pop struct from stack into temp
		llvm::Value* structTempElem = createEntryAlloca(stackElementTy, "struct_temp_elem");
		builder->CreateCall(stackPopFn, {stackPtrVal, structTempElem});

		// Load the struct pointer
		llvm::Value* structValuePtr = builder->CreateStructGEP(stackElementTy, structTempElem, 0, "struct_value_ptr");
		structPtr = builder->CreateLoad(ptrTy, structValuePtr, "struct_ptr");

		// Calculate field offset and store value
		auto fieldOffset = builder->getInt64(matchingField->offset);
		auto bytePtr = builder->CreateGEP(builder->getInt8Ty(), structPtr, fieldOffset, "field_byte_ptr");

		storeFieldValue(*matchingField, valueTempElem, bytePtr, true);

		// Push the struct back onto the stack for chaining, as the kind its slot was. Always: the
		// `>>field!` form that suppressed this is gone, and callers write `>>field drop`.
		llvm::Value* structKind = builder->CreateLoad(builder->getInt8Ty(),
				builder->CreateStructGEP(stackElementTy, structTempElem, 3, "struct_kind_ptr"), "struct_kind");
		builder->CreateCall(pushPtrKindFn, {ctx, structPtr, structKind});
	}

	// The qd_make* entry point that builds an array of `elemType`. A type parameter of the
	// enclosing generic reaches qd_makea, whose array adopts a type on first append, because
	// generics are erased and the concrete type is not known at run time.
	std::string LlvmGenerator::Impl::arrayMakeFunction(const std::string& elemType) {
		switch (valueKind(elemType)) {
		case ValueKind::Int:
			return "qd_makei";
		case ValueKind::Float:
			return "qd_makef";
		case ValueKind::D128:
			return "qd_maked";
		case ValueKind::Str:
			return "qd_makes";
		case ValueKind::Ptr:
			return "qd_makep";
		case ValueKind::Any:
			break;
		}
		return "qd_makea";
	}

	// Builds an array of `elemType` from the size already on the Quadrate stack.
	void LlvmGenerator::Impl::callArrayMake(const std::string& elemType, llvm::Value* ctx) {
		const std::string fnName = arrayMakeFunction(elemType);
		builder->CreateCall(declareRuntimeFunction(fnName), {ctx});
	}

	// Emits `[n]T` for a T whose zero is a value that has to be built rather than a bit pattern
	// -- a struct instance, or an empty array. The size is already on the Quadrate stack.
	//
	// The array itself comes from qd_makep, the same entry point the scalar forms use, so the
	// size is validated in one place -- a negative size reports "makep: negative size" rather
	// than reaching qd_array_create, where it became a huge size_t, a failed malloc and a null
	// array that only showed up as "len: null array" further down the program. The loop then
	// overwrites each of the n null slots with whatever `emitElement` pushes.
	void LlvmGenerator::Impl::generateFilledArray(llvm::Value* ctx, const std::function<void()>& emitElement) {
		// Take the size for the loop bound, then put it back for qd_makep to consume.
		llvm::Value* count = generateInlinePopInt(ctx);
		builder->CreateCall(pushIntFn, {ctx, count});

		llvm::Function* makepFn = declareRuntimeFunction("qd_makep");
		llvm::Function* dupFn = declareRuntimeFunction("qd_dup");
		llvm::Function* setFn = declareRuntimeFunction("qd_set");

		builder->CreateCall(makepFn, {ctx});

		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
		llvm::BasicBlock& entryBlock = currentFn->getEntryBlock();
		llvm::IRBuilder<> entryBuilder(&entryBlock, entryBlock.getFirstInsertionPt());
		llvm::Value* idxPtr = entryBuilder.CreateAlloca(int64Ty, nullptr, "fill_idx");
		builder->CreateStore(builder->getInt64(0), idxPtr);

		auto* condBlock = llvm::BasicBlock::Create(*context, "arrfill_cond", currentFn);
		auto* bodyBlock = llvm::BasicBlock::Create(*context, "arrfill_body", currentFn);
		auto* doneBlock = llvm::BasicBlock::Create(*context, "arrfill_done", currentFn);

		builder->CreateBr(condBlock);

		builder->SetInsertPoint(condBlock);
		llvm::Value* idx = builder->CreateLoad(int64Ty, idxPtr, "arrfill_i");
		builder->CreateCondBr(builder->CreateICmpSLT(idx, count, "arrfill_cmp"), bodyBlock, doneBlock);

		// ( arr -- arr ) per iteration: dup the array, push the index, build the struct, and
		// let `set` consume the three of them.
		builder->SetInsertPoint(bodyBlock);
		builder->CreateCall(dupFn, {ctx});
		builder->CreateCall(pushIntFn, {ctx, builder->CreateLoad(int64Ty, idxPtr, "arrfill_i2")});
		emitElement();
		builder->CreateCall(setFn, {ctx});
		llvm::Value* nextIdx = builder->CreateAdd(
				builder->CreateLoad(int64Ty, idxPtr, "arrfill_i3"), builder->getInt64(1), "arrfill_next");
		builder->CreateStore(nextIdx, idxPtr);
		builder->CreateBr(condBlock);

		builder->SetInsertPoint(doneBlock);
	}

	// Pushes a field's default, in the field's own representation.
	// A default is generated inline where the struct is constructed, but names what its declaration
	// sees: the constructing function's own names are set aside, or a local called `K` would stand
	// in for the constant `K`.
	void LlvmGenerator::Impl::generateFieldDefault(
			const StructLayout& layout, const FieldInfo& field, llvm::Value* ctx) {
		auto outerLocals = std::exchange(localVariables, {});
		auto outerStructTypes = std::exchange(localVariableStructTypes, {});
		auto outerCapturedRefs = std::exchange(capturedVariableRefs, {});
		auto outerHeapCaptures = std::exchange(heapAllocatedCaptures, {});
		auto outerIndirect = std::exchange(indirectLocalVariables, {});
		auto outerClosures = std::exchange(closureVariables, {});
		auto outerIterators = std::exchange(iteratorVars, {});
		auto outerFloatIterators = std::exchange(iteratorFloatVars, {});
		auto outerAliases = std::exchange(functionPointerAliases, {});

		for (IAstNode* node : field.defaultValue) {
			generateNode(node, ctx);
		}
		if (field.defaultCast != CastDirection::NONE) {
			generateCastInstructions({field.defaultCast}, layout.name + "." + field.name, false, ctx);
		}

		// A local the default itself declared, from a word spliced into it, is still released with
		// the function's others, under a key no source name can match
		for (const auto& [name, slot] : localVariables) {
			const std::string key = name + "#" + std::to_string(loopShadowCounter++);
			outerLocals[key] = slot;
			if (indirectLocalVariables.count(name)) {
				outerIndirect.insert(key);
			}
		}
		localVariables = std::move(outerLocals);
		localVariableStructTypes = std::move(outerStructTypes);
		capturedVariableRefs = std::move(outerCapturedRefs);
		heapAllocatedCaptures = std::move(outerHeapCaptures);
		indirectLocalVariables = std::move(outerIndirect);
		closureVariables = std::move(outerClosures);
		iteratorVars = std::move(outerIterators);
		iteratorFloatVars = std::move(outerFloatIterators);
		functionPointerAliases = std::move(outerAliases);
	}

	// `[n]T` for a struct T: n distinct `T {}`. Null slots are what makes field access on an
	// unfilled one segfault, so the zero of a struct is a constructed one. The validator has
	// already checked that every field has a default, which is what makes `Point {}` legal.
	void LlvmGenerator::Impl::generateStructFilledArray(const std::string& structName,
			const std::unordered_map<std::string, CastDirection>& defaultCasts, llvm::Value* ctx) {
		const StructLayout* layoutPtr = findStructDefinition(structName);
		if (layoutPtr == nullptr) {
			std::cerr << "quadc: error: internal: Unknown struct type in array literal: " << structName << std::endl;
			compilationFailed = true;
			return;
		}
		const StructLayout& layout = *layoutPtr;
		generateFilledArray(ctx, [&] {
			for (const auto& field : layout.fields) {
				generateFieldDefault(layout, field, ctx);
				if (auto it = defaultCasts.find(field.name);
						it != defaultCasts.end() && it->second != CastDirection::NONE) {
					generateCastInstructions({it->second}, structName + "." + field.name, false, ctx);
				}
			}
			generateStructConstruction(layout.name, ctx);
		});
	}

	// `[n][]T` : n distinct empty arrays. The zero of an array is an empty one, the way the zero
	// of str is a real empty string rather than null -- a null slot only shows up later, as
	// "len: null array" from the first thing that reads it.
	void LlvmGenerator::Impl::generateArrayFilledArray(const std::string& elemType, llvm::Value* ctx) {
		const std::string inner = elemType.substr(2);
		generateFilledArray(ctx, [&] {
			builder->CreateCall(pushIntFn, {ctx, builder->getInt64(0)});
			callArrayMake(inner, ctx);
		});
	}

	// Emits the `[size]T` form. The size expression leaves one integer on the Quadrate stack
	// (or zero is pushed when the size was left out, as in `[]i64`), then the entry point for
	// the element type pops it and returns the array.
	void LlvmGenerator::Impl::generateSizedArrayLiteral(AstNodeArrayLiteral* arrayLiteral, llvm::Value* ctx) {
		const auto& sizeExpr = arrayLiteral->elements();
		if (sizeExpr.empty()) {
			builder->CreateCall(pushIntFn, {ctx, builder->getInt64(0)});
		} else {
			for (const auto& node : sizeExpr) {
				generateNode(node.get(), ctx);
			}
		}

		const std::string elemType = resolveTypeName(arrayLiteral->elementType());

		// The two element types whose zero has to be built rather than allocated. `[]T` builds none:
		// generating one anyway would never end for `struct Node { kids:[]Node = []Node }`.
		if (isKnownStruct(elemType) && !sizeExpr.empty()) {
			generateStructFilledArray(elemType, arrayLiteral->defaultCasts(), ctx);
			return;
		}
		if (isArrayType(elemType)) {
			generateArrayFilledArray(elemType, ctx);
			return;
		}

		callArrayMake(elemType, ctx);
	}

	void LlvmGenerator::Impl::generateArrayLiteral(AstNodeArrayLiteral* arrayLiteral, llvm::Value* ctx) {
		const auto& elements = arrayLiteral->elements();
		size_t numElements = elements.size();

		// `[size]T` -- the nodes above are the size expression, not elements. This is the
		// lowering `make<T>` used to have: the size goes on the stack and one of the qd_make*
		// entry points allocates and zero-fills.
		if (arrayLiteral->hasElementType()) {
			generateSizedArrayLiteral(arrayLiteral, ctx);
			return;
		}

		// qd_array* qd_array_create(size_t capacity, qd_array_type type)
		llvm::Function* createArrayFn =
				declareRuntimeFunction("qd_array_create", llvm::FunctionType::get(ptrTy, {int64Ty, int32Ty}, false));

		if (numElements == 0) {
			// Empty array - element type unknown until the first append (QD_ARRAY_TYPE_ANY = 4).
			// Creating it as INT meant `[] "x" append` failed at run time, and made a generic
			// `map<T, U>` impossible to write: the result array could only ever hold integers.
			llvm::Value* arrPtr =
					builder->CreateCall(createArrayFn, {builder->getInt64(8), builder->getInt32(4)}, "empty_arr");
			builder->CreateCall(pushArrayFn, {ctx, arrPtr});
			return;
		}

		// An element that is not a scalar literal -- a nested array literal, a struct
		// literal, a local, a call -- cannot be emitted by the constant path below, which
		// reads its value straight out of the AST. Such elements used to be skipped in
		// silence: `7 -> x  [x 2 3]` compiled to the two-element array `[2 3]`, and a
		// nested `[[1 2] [3 4]]` would have done the same had the parser accepted it.
		//
		// Build through the Quadrate stack instead. The array goes on the stack, each
		// element generates itself on top of it, and `append` consumes the pair and leaves
		// the array -- which is where this function has to leave it anyway. The array is
		// created as QD_ARRAY_TYPE_ANY (4) and adopts its element type from the first value
		// appended, exactly as `[] x append` does, so a nested array yields an array of
		// pointers without anything here having to work out the element type statically.
		// A d128 literal goes the same way: the constant path lays out eight-byte elements,
		// and a d128 array's are sixteen.
		bool allScalarLiterals = true;
		for (const auto& elemPtr : elements) {
			if (elemPtr->type() != IAstNode::Type::LITERAL ||
					static_cast<AstNodeLiteral*>(elemPtr.get())->literalType() == AstNodeLiteral::LiteralType::D128) {
				allScalarLiterals = false;
				break;
			}
		}

		if (!allScalarLiterals) {
			llvm::Function* appendFn = declareRuntimeFunction("qd_append");

			llvm::Value* dynArr = builder->CreateCall(
					createArrayFn, {builder->getInt64(numElements), builder->getInt32(4)}, "arr_dyn");
			builder->CreateCall(pushArrayFn, {ctx, dynArr});
			for (const auto& elemPtr : elements) {
				generateNode(elemPtr.get(), ctx);
				builder->CreateCall(appendFn, {ctx});
			}
			return;
		}

		// Determine array element type from first element
		// QD_ARRAY_TYPE_INT = 0, QD_ARRAY_TYPE_FLOAT = 1, QD_ARRAY_TYPE_STR = 2, QD_ARRAY_TYPE_PTR = 3
		int32_t arrayType = 0; // Default to INT
		IAstNode* firstElem = elements[0].get();
		if (firstElem->type() == IAstNode::Type::LITERAL) {
			auto* lit = static_cast<AstNodeLiteral*>(firstElem);
			if (lit->literalType() == AstNodeLiteral::LiteralType::FLOAT) {
				arrayType = 1; // FLOAT
			} else if (lit->literalType() == AstNodeLiteral::LiteralType::STRING) {
				arrayType = 2; // STR
			}
		}

		// Declare array functions if not already declared
		llvm::Function* pushIntArrFn =
				declareRuntimeFunction("qd_array_push_int", llvm::FunctionType::get(int32Ty, {ptrTy, int64Ty}, false));
		llvm::Function* pushFloatArrFn = declareRuntimeFunction(
				"qd_array_push_float", llvm::FunctionType::get(int32Ty, {ptrTy, builder->getDoubleTy()}, false));
		llvm::Function* pushPtrArrFn =
				declareRuntimeFunction("qd_array_push_ptr", llvm::FunctionType::get(int32Ty, {ptrTy, ptrTy}, false));

		// Create array with initial capacity
		llvm::Value* arrPtr = builder->CreateCall(createArrayFn,
				{builder->getInt64(numElements), builder->getInt32(static_cast<uint32_t>(arrayType))}, "arr_ptr");

		// Push elements to the array
		for (const auto& elemPtr : elements) {
			IAstNode* elem = elemPtr.get();
			if (elem->type() == IAstNode::Type::LITERAL) {
				auto* lit = static_cast<AstNodeLiteral*>(elem);
				if (lit->literalType() == AstNodeLiteral::LiteralType::INTEGER ||
						lit->literalType() == AstNodeLiteral::LiteralType::BOOL) {
					int64_t val = 0;
					if (lit->literalType() == AstNodeLiteral::LiteralType::BOOL) {
						val = predefinedConstantValue(lit->value());
					} else {
						parseIntegerLiteral(lit->value(), val);
					}
					if (arrayType == 1) {
						// Coerce int to float
						builder->CreateCall(pushFloatArrFn,
								{arrPtr, llvm::ConstantFP::get(builder->getDoubleTy(), static_cast<double>(val))});
					} else {
						builder->CreateCall(pushIntArrFn, {arrPtr, builder->getInt64(static_cast<uint64_t>(val))});
					}
				} else if (lit->literalType() == AstNodeLiteral::LiteralType::FLOAT) {
					double val = floatLiteralOr(lit->value(), 0.0);
					if (arrayType == 0) {
						// Coerce float to int for int array
						builder->CreateCall(pushIntArrFn,
								{arrPtr, builder->getInt64(static_cast<uint64_t>(static_cast<int64_t>(val)))});
					} else {
						builder->CreateCall(
								pushFloatArrFn, {arrPtr, llvm::ConstantFP::get(builder->getDoubleTy(), val)});
					}
				} else if (lit->literalType() == AstNodeLiteral::LiteralType::STRING) {
					const std::string strVal = decodeStringLiteral(lit->value());
					// Create qd_string and push
					llvm::Function* createStrFn =
							declareRuntimeFunction("qd_string_create", llvm::FunctionType::get(ptrTy, {ptrTy}, false));
					llvm::Value* strConstant = builder->CreateGlobalString(strVal, "arr_str");
					llvm::Value* qdStr = builder->CreateCall(createStrFn, {strConstant}, "qd_str");
					builder->CreateCall(pushPtrArrFn, {arrPtr, qdStr});
					// Release our reference since array now owns it
					builder->CreateCall(qdStringReleaseFn, {qdStr});
				}
			}
		}

		// Push array pointer onto the Quadrate stack
		builder->CreateCall(pushArrayFn, {ctx, arrPtr});
	}

	void LlvmGenerator::Impl::pushDeferScope() {
		deferScopeStack.push_back(std::vector<DeferEntry>());
	}

	void LlvmGenerator::Impl::popDeferScope() {
		if (!deferScopeStack.empty()) {
			deferScopeStack.pop_back();
		}
	}

	void LlvmGenerator::Impl::registerDefer(AstNodeDefer* deferNode, llvm::Value* ctx) {
		(void)ctx;
		if (deferScopeStack.empty()) {
			pushDeferScope();
		}

		// The flag lives in the entry block so it dominates every exit, and starts false so a
		// path that skips this statement leaves it false.
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
		llvm::BasicBlock& entryBlock = currentFn->getEntryBlock();
		llvm::IRBuilder<> entryBuilder(&entryBlock, entryBlock.getFirstInsertionPt());
		llvm::Value* reached = entryBuilder.CreateAlloca(builder->getInt1Ty(), nullptr, "defer_reached");
		entryBuilder.CreateStore(builder->getInt1(false), reached);

		// Reaching the `defer` statement is what arms it.
		builder->CreateStore(builder->getInt1(true), reached);

		deferScopeStack.back().push_back(DeferEntry{deferNode, reached});
	}

	void LlvmGenerator::Impl::emitDeferScope(llvm::Value* ctx) {
		if (deferScopeStack.empty()) {
			return;
		}

		// Copy: generating a defer body pushes a scope of its own, which can reallocate the stack
		// this one is in.
		std::vector<DeferEntry> currentScope = deferScopeStack.back();

		// Execute defers in REVERSE order (LIFO)
		for (auto it = currentScope.rbegin(); it != currentScope.rend(); ++it) {
			AstNodeDefer* deferNode = it->node;
			llvm::Value* reached = it->reached;

			// Nothing to guard against if the block already ended (e.g. the body panicked).
			if (builder->GetInsertBlock() == nullptr || isTerminated(builder->GetInsertBlock())) {
				break;
			}

			llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
			llvm::BasicBlock* runBB = llvm::BasicBlock::Create(*context, "defer.run", currentFn);
			llvm::BasicBlock* skipBB = llvm::BasicBlock::Create(*context, "defer.skip", currentFn);

			llvm::Value* wasReached = builder->CreateLoad(builder->getInt1Ty(), reached, "defer_was_reached");
			builder->CreateCondBr(wasReached, runBB, skipBB);

			builder->SetInsertPoint(runBB);
			// Disarm before running, so a defer inside a loop body does not fire again on a
			// later iteration that did not reach it.
			builder->CreateStore(builder->getInt1(false), reached);
			// A function's own defers run once its body is over, so there is no return block left
			// to go to: a `?`, `panic` or `return` in one ends that defer, and the rest still run.
			// So too for a loop's defers when the function is being left from the loop. At the end of
			// an iteration it leaves the function, by way of the defers of that loop still to run.
			llvm::BasicBlock* enclosingReturnBlock = currentFunctionReturnBlock;
			if (!currentFunctionReturnBlock) {
				currentFunctionReturnBlock = skipBB;
			}
			// A `defer` in this one runs when this one ends, however it ends
			llvm::BasicBlock* endOfDefer = enterDeferScope();
			for (auto* child : deferNode->children()) {
				generateNode(child, ctx);
			}
			emitDeferScope(ctx);
			leaveDeferScope(endOfDefer, ctx);
			currentFunctionReturnBlock = enclosingReturnBlock;
			if (builder->GetInsertBlock() != nullptr && !isTerminated(builder->GetInsertBlock())) {
				builder->CreateBr(skipBB);
			}

			builder->SetInsertPoint(skipBB);
		}
	}

	void LlvmGenerator::Impl::executeDeferScope(llvm::Value* ctx) {
		if (deferScopeStack.empty()) {
			return;
		}
		emitDeferScope(ctx);
		deferScopeStack.pop_back();
	}

	// A `return`, `?` or `panic` in a loop body goes to a block of the loop's own, which runs the
	// iteration's defers and carries on to the enclosing loop's, or to the function's return block.
	// So too in the body of a `defer`, for the defers nested in it.
	llvm::BasicBlock* LlvmGenerator::Impl::enterDeferScope() {
		pushDeferScope();
		llvm::BasicBlock* enclosing = currentFunctionReturnBlock;
		if (enclosing) {
			currentFunctionReturnBlock =
					llvm::BasicBlock::Create(*context, "scope.return", builder->GetInsertBlock()->getParent());
		}
		return enclosing;
	}

	void LlvmGenerator::Impl::leaveDeferScope(llvm::BasicBlock* enclosing, llvm::Value* ctx) {
		llvm::BasicBlock* leaveBB = currentFunctionReturnBlock;
		if (enclosing) {
			if (deferScopeStack.back().empty() || leaveBB->use_empty()) {
				// Nothing to run on the way out, or no way out
				leaveBB->replaceAllUsesWith(enclosing);
				leaveBB->eraseFromParent();
			} else {
				llvm::IRBuilderBase::InsertPointGuard guard(*builder);
				builder->SetInsertPoint(leaveBB);
				// The function is already being left, so a `?`, `panic` or `return` in one of these
				// ends that defer only, as in a function's own.
				currentFunctionReturnBlock = nullptr;
				emitDeferScope(ctx);
				builder->CreateBr(enclosing);
			}
			currentFunctionReturnBlock = enclosing;
		}
		popDeferScope();
	}

	std::string LlvmGenerator::Impl::findLastStructConstruction(IAstNode* node) {
		if (!node) {
			return "";
		}

		std::string result;

		// Check if this node is a struct construction (identifier that's a struct name)
		if (auto* ident = dynamic_cast<AstNodeIdentifier*>(node)) {
			if (structDefinitions.find(ident->name()) != structDefinitions.end()) {
				result = ident->name();
			}
		}

		// Check if this node is an explicit struct construction ('new StructName')
		if (auto* construct = dynamic_cast<AstNodeStructConstruction*>(node)) {
			result = construct->structName();
		}

		// Recursively search children
		for (auto* child : node->children()) {
			std::string childResult = findLastStructConstruction(child);
			if (!childResult.empty()) {
				result = childResult; // Keep the last one found
			}
		}

		return result;
	}

} // namespace Qd
