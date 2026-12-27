// Local variable generation for LLVM code generator
// Extracted from generator_nodes.cc for maintainability

#include "generator_impl.h"

namespace Qd {

	void LlvmGenerator::Impl::generateLocal(AstNodeLocal* local, llvm::Value* ctx) {
		if (local->isWordEnd()) {
			generateWordEnd(local);
			return;
		}
		// Handle multiple assignment: -> a b c pops 3 values into a, b, c respectively
		const std::vector<std::string>& names = local->names();
		const auto& checks = local->storeChecks();
		for (size_t i = 0; i < names.size(); i++) {
			// A global checks the value as it stores it
			const bool checked = i < checks.size();
			if (checked && !findGlobalVar(names[i])) {
				generateStoreCheck(checks[i], ctx);
			}
			generateLocalOne(names[i], local->line(), checked ? checks[i].type.pointee : "", ctx);
		}
	}

	// Stops the program unless the value about to be stored has the type the local must keep. Native
	// code has no value of unknown type: whatever takes or leaves an `any` is not native.
	void LlvmGenerator::Impl::generateStoreCheck(const AstNodeLocal::StoreCheck& check, llvm::Value* ctx) {
		if (useCompileTimeStack) {
			return;
		}
		uint64_t type = 0;
		switch (check.type) {
		case CastDirection::ANY_TO_INT:
			type = 0; // QD_STACK_TYPE_INT
			break;
		case CastDirection::ANY_TO_FLOAT:
			type = 1; // QD_STACK_TYPE_FLOAT
			break;
		case CastDirection::ANY_TO_PTR:
			type = 2; // QD_STACK_TYPE_PTR
			break;
		case CastDirection::ANY_TO_STR:
			type = 3; // QD_STACK_TYPE_STR
			break;
		case CastDirection::ANY_TO_D128:
			type = kStackTypeD128;
			break;
		default:
			return;
		}
		llvm::Function* checkFn = declareRuntimeFunction(
				"qd_check_local", llvm::FunctionType::get(execResultTy, {contextPtrTy, int64Ty, ptrTy, ptrTy}, false));
		builder->CreateCall(checkFn, {ctx, builder->getInt64(type), checkedPointee(check.type.pointee),
											 getOrCreateGlobalString(check.name)});
	}

	// A spliced word's locals are released where a call would have returned, rather than held
	// until the caller does. The slot is marked unset, so neither the caller's cleanup nor the
	// next time round a loop releases it again. Integers, in native code or out of it, hold
	// nothing.
	void LlvmGenerator::Impl::generateWordEnd(AstNodeLocal* end) {
		if (useCompileTimeStack || currentFunctionIsIntegerOnly) {
			return;
		}
		for (const std::string& name : end->names()) {
			auto it = localVariables.find(name);
			if (it == localVariables.end()) {
				continue;
			}
			emitSlotRelease(it->second, name + "_end");
			builder->CreateStore(builder->getInt32(static_cast<uint32_t>(-1)),
					builder->CreateStructGEP(stackElementTy, it->second, 1, name + "_end_type"));
		}
	}

	// A variable a closure captures lives in a refcounted block, { refcount, slot }, so that the
	// closure can outlive the frame. The alloca returned holds a pointer to the slot.
	llvm::AllocaInst* LlvmGenerator::Impl::createCapturedSlot(const std::string& name) {
		// Variable will be captured by a closure - allocate on heap for escaped closure support
		// Layout: { int64_t refcount, qd_stack_element_t elem } = 32 bytes
		// Create alloca to hold the heap pointer (to the elem part, not the refcount)
		llvm::AllocaInst* localAlloca = createEntryAlloca(ptrTy, (name + "_ptr").c_str());

		// Null until the declaration runs, so a declaration inside a branch that is never
		// taken leaves nothing to release and the release below has something to test.
		{
			llvm::IRBuilder<> entryBuilder(localAlloca->getParent(), std::next(localAlloca->getIterator()));
			entryBuilder.CreateStore(llvm::Constant::getNullValue(ptrTy), localAlloca);
		}

		// The block is allocated *here*, where the declaration runs, not once in the entry
		// block. One block per declaration is what gives a loop body one binding per
		// iteration: the entry-block version handed every iteration's closure a pointer to
		// the same block, so closures that outlived the loop all read the last value
		// written to it. The previous iteration's block is released first, leaving it alive
		// only for whatever captured it.
		emitCaptureBlockRelease(builder->CreateLoad(ptrTy, localAlloca, name + "_prev"), name);

		// 8 bytes refcount + 24 bytes qd_stack_element_t = 32 bytes
		llvm::Value* heapBlock = builder->CreateCall(mallocFn, {builder->getInt64(32)}, name + "_heap_block");

		// Initialize refcount to 1 -- this slot's own reference
		builder->CreateStore(builder->getInt64(1), heapBlock);

		// Get pointer to the qd_stack_element_t (at offset 8)
		llvm::Value* heapPtr =
				builder->CreateGEP(builder->getInt8Ty(), heapBlock, builder->getInt64(8), name + "_heap");

		// Initialize type field to -1 (uninitialized marker)
		llvm::Value* typePtr = builder->CreateStructGEP(stackElementTy, heapPtr, 1, name + "_init_type");
		builder->CreateStore(builder->getInt32(static_cast<uint32_t>(-1)), typePtr);

		// Store elem pointer in the alloca (this is what code accesses)
		builder->CreateStore(heapPtr, localAlloca);

		indirectLocalVariables.insert(name);
		return localAlloca;
	}

	// A named parameter as a local. One a closure captures goes in a captured slot, as a
	// captured `-> name` does: on the machine stack, a closure that outlived the call read a
	// dead frame.
	void LlvmGenerator::Impl::bindParameter(const std::string& name, llvm::Value* ctx) {
		llvm::Value* slot = nullptr;
		if (heapAllocatedCaptures.count(name)) {
			llvm::AllocaInst* ref = createCapturedSlot(name);
			localVariables[name] = ref;
			slot = builder->CreateLoad(ptrTy, ref, name + "_slot");
		} else {
			llvm::Function* fn = builder->GetInsertBlock()->getParent();
			llvm::IRBuilder<> entryBuilder(&fn->getEntryBlock(), fn->getEntryBlock().begin());
			llvm::AllocaInst* alloca = entryBuilder.CreateAlloca(stackElementTy, nullptr, name);
			// -1 marks the slot as not yet holding anything
			entryBuilder.CreateStore(entryBuilder.getInt32(static_cast<uint32_t>(-1)),
					entryBuilder.CreateStructGEP(stackElementTy, alloca, 1, name + "_init_type"));
			localVariables[name] = alloca;
			slot = alloca;
		}
		llvm::Value* stackPtrPtr = builder->CreateStructGEP(contextStructTy, ctx, 0, "stack_ptr");
		builder->CreateCall(stackPopFn, {builder->CreateLoad(ptrTy, stackPtrPtr, "stack"), slot});
	}

	// The store reads the slot by the global's declared type, which an `any` or a type
	// parameter's value need not hold: another type stops the program, as it does for a call's
	// argument, and an i64 widens to an f64 or a d128. `pointee` is the pointer type a value of
	// unknown type must have; empty when the type is known.
	void LlvmGenerator::Impl::checkGlobalStore(llvm::Value* slot, const std::string& name, const std::string& typeName,
			const std::string& pointee, llvm::Value* ctx) {
		uint32_t type = 0; // QD_STACK_TYPE_INT
		if (typeName == "f64") {
			type = 1; // QD_STACK_TYPE_FLOAT
		} else if (typeName == "d128") {
			type = kStackTypeD128;
		} else if (typeName == "str") {
			type = 3; // QD_STACK_TYPE_STR
		} else if (globalHoldsPointer(typeName)) {
			type = 2; // QD_STACK_TYPE_PTR
		}
		llvm::Function* checkFn = declareRuntimeFunction("qd_check_global",
				llvm::FunctionType::get(builder->getVoidTy(), {contextPtrTy, ptrTy, int64Ty, ptrTy, ptrTy}, false));
		auto check = [&]() {
			builder->CreateCall(checkFn, {ctx, slot, builder->getInt64(type), checkedPointee(pointee),
												 getOrCreateGlobalString("-> " + name)});
		};
		if (!pointee.empty()) {
			check(); // the tag alone does not say which pointer it is
			return;
		}
		llvm::Value* tag = builder->CreateLoad(
				int32Ty, builder->CreateStructGEP(stackElementTy, slot, 1, name + "_g_tp"), name + "_g_tag");
		llvm::Function* fn = builder->GetInsertBlock()->getParent();
		auto* otherBB = llvm::BasicBlock::Create(*context, "gstore_other", fn);
		auto* storeBB = llvm::BasicBlock::Create(*context, "gstore", fn);
		builder->CreateCondBr(builder->CreateICmpEQ(tag, builder->getInt32(type)), storeBB, otherBB);

		builder->SetInsertPoint(otherBB);
		check();
		builder->CreateBr(storeBB);

		builder->SetInsertPoint(storeBB);
	}

	// Moves the top of the stack into a local's slot, its own or one a closure captured
	void LlvmGenerator::Impl::popIntoSlot(llvm::Value* slot, const std::string& name, llvm::Value* ctx) {
		// ALWAYS release the old value before storing the new one: this handles both explicit
		// reassignment and loop iterations. On the first assignment the slot is unset (type -1)
		// and there is nothing to release.
		emitSlotRelease(slot, name + "_old");

		// Get the stack pointer from context
		llvm::Value* stackPtrPtr = builder->CreateStructGEP(contextStructTy, ctx, 0, "stack_ptr");
		llvm::Value* stackPtr = builder->CreateLoad(ptrTy, stackPtrPtr, "stack");

		// Call qd_stack_pop to pop the value from the runtime stack
		// Note: We can't optimize this for "integer-only" functions because even if the
		// function parameters are integers, the function body may create/use non-integer
		// values like structs and pointers.
		llvm::Value* popResult = builder->CreateCall(stackPopFn, {stackPtr, slot});

		// Check result for errors (0 = success, non-zero = error)
		llvm::Value* popFailed = builder->CreateICmpNE(popResult, builder->getInt32(0), name + "_pop_failed");
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
		llvm::BasicBlock* popErrorBB = llvm::BasicBlock::Create(*context, name + "_pop_error", currentFn);
		llvm::BasicBlock* popOkBB = llvm::BasicBlock::Create(*context, name + "_pop_ok", currentFn);
		builder->CreateCondBr(popFailed, popErrorBB, popOkBB);

		// Error block: print error and abort
		builder->SetInsertPoint(popErrorBB);
		emitFatalError(ctx, "Fatal error: Stack underflow when assigning to local variable\n");

		// Continue in success block
		builder->SetInsertPoint(popOkBB);
	}

	void LlvmGenerator::Impl::generateLocalOne(
			const std::string& name, size_t lineNum, const std::string& pointee, llvm::Value* ctx) {
		// `-> global` always stores to the LLVM global, regardless of which
		// stack is active. Checked before the native / runtime paths so
		// native functions also hit the global instead of a shadowing alloca.
		// Stores are volatile to match the volatile-load convention over in
		// generateIdentifier — together they prevent the optimizer from
		// elide-and-forward across function-call boundaries.
		{
			if (const GlobalVar* global = findGlobalVar(name)) {
				llvm::GlobalVariable* gv = global->gv;

				auto storeVolatile = [&](llvm::Value* v) {
					auto* s = builder->CreateStore(v, gv);
					s->setVolatile(true);
				};

				if (useCompileTimeStack) {
					llvm::Value* v = compileTimeStack.back();
					compileTimeStack.pop_back();
					storeVolatile(v);
					return;
				}

				const std::string& typeName = global->type;
				llvm::Value* stackPtrPtr = builder->CreateStructGEP(contextStructTy, ctx, 0, "stack_ptr_for_g");
				llvm::Value* stackPtr = builder->CreateLoad(ptrTy, stackPtrPtr, "stack_for_g");
				llvm::AllocaInst* tmp = createEntryAlloca(stackElementTy, (name + "_g_tmp").c_str());
				builder->CreateCall(stackPopFn, {stackPtr, tmp});
				llvm::Value* valuePtr = builder->CreateStructGEP(stackElementTy, tmp, 0, name + "_g_vp");
				if (typeName != "any") {
					checkGlobalStore(tmp, name, typeName, pointee, ctx);
				}

				if (typeName == "any") {
					// The whole slot, type tag included. What it held is released once the new
					// value is in place, as below.
					llvm::AllocaInst* old = createEntryAlloca(stackElementTy, (name + "_g_old").c_str());
					auto* held = builder->CreateLoad(stackElementTy, gv, name + "_g_held");
					held->setVolatile(true);
					builder->CreateStore(held, old);
					storeVolatile(builder->CreateLoad(stackElementTy, tmp, name + "_g_slot"));
					emitSlotRelease(old, name + "_g_old");
				} else if (typeName == "f64") {
					llvm::Value* v = builder->CreateLoad(builder->getDoubleTy(), valuePtr, name + "_g_f");
					storeVolatile(v);
				} else if (typeName == "d128") {
					storeVolatile(loadSlotValue(valuePtr, name + "_g_q"));
				} else if (typeName == "str" || globalHoldsPointer(typeName)) {
					// Struct, array and function-value globals store a pointer just like `ptr`/`str`.
					llvm::Value* v = builder->CreateLoad(ptrTy, valuePtr, name + "_g_p");
					// A global owns what it holds (specification 11.2.2), so the store has to
					// hand back the reference the slot held before taking over the one the
					// stack supplied. It did not, and the old value was leaked -- invisible
					// while a `str` global started null and a struct global was usually
					// assigned once, but `"a" -> s  "b" -> s` lost "a" every time.
					llvm::Value* old = builder->CreateLoad(ptrTy, gv, name + "_g_old");
					llvm::cast<llvm::LoadInst>(old)->setVolatile(true);
					storeVolatile(v);
					// Unconditionally, and after the store: `s -> s` reads through a retain and
					// so arrives holding a second reference, which is exactly the one this
					// hands back. Skipping the release when the pointer is unchanged would
					// leak that one instead. Both release calls ignore a null old value.
					releaseOfType(old, typeName);
				} else {
					llvm::Value* v = builder->CreateLoad(int64Ty, valuePtr, name + "_g_i");
					storeVolatile(v);
				}
				return;
			}
		}

		// Compile-time stack path: store to an alloca of the value's type
		if (useCompileTimeStack) {
			if (name == "_") {
				// Discard
				compileTimeStack.pop_back();
				return;
			}
			llvm::Value* val = compileTimeStack.back();
			compileTimeStack.pop_back();

			// Find or create alloca for this local
			auto it = nativeLocalVariables.find(name);
			const bool clash = it != nativeLocalVariables.end() && it->second->getAllocatedType() != val->getType();
			// The body is dropped for it; a new alloca keeps the rest of it well typed until then
			nativeTypeClash = nativeTypeClash || clash;
			if (it == nativeLocalVariables.end() || clash) {
				// Create alloca in entry block with the value's type (i64 or f64)
				llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
				llvm::IRBuilder<> tmpBuilder(&currentFn->getEntryBlock(), currentFn->getEntryBlock().begin());
				auto* alloca = tmpBuilder.CreateAlloca(val->getType(), nullptr, name);
				nativeLocalVariables[name] = alloca;
				it = nativeLocalVariables.find(name);
			}
			builder->CreateStore(val, it->second);
			return;
		}

		// Special case: -> _ means discard (drop) the value without storing it
		// This is useful for ignoring return values from functions:
		//   json::get_string -> _ -> value   // discard found flag, keep value
		//   get_triple -> _ -> mid -> _      // keep only middle value
		if (name == "_") {
			generateInlineDrop(ctx);
			return;
		}

		// First check if this is a captured variable reference (inside closure body)
		// If so, we should store to the captured location, not create a new local
		auto capIt = capturedVariableRefs.find(name);
		if (capIt != capturedVariableRefs.end()) {
			// This is a captured variable - load the pointer and store the value there
			llvm::AllocaInst* ptrAlloca = capIt->second;
			llvm::Value* outerVarPtr = builder->CreateLoad(ptrTy, ptrAlloca, name + "_cap_store_ptr");

			popIntoSlot(outerVarPtr, name, ctx);
			return;
		}

		// Check if this variable already exists (reuse the alloca if so)
		llvm::AllocaInst* localAlloca;
		auto it = localVariables.find(name);
		bool isNewVariable = (it == localVariables.end());
		bool isCaptured = heapAllocatedCaptures.find(name) != heapAllocatedCaptures.end();

		if (isNewVariable) {
			llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
			llvm::IRBuilder<> tmpBuilder(&currentFn->getEntryBlock(), currentFn->getEntryBlock().begin());

			if (isCaptured) {
				localAlloca = createCapturedSlot(name);
			} else {
				// Normal case: Create alloca for the stack element in the entry block
				localAlloca = tmpBuilder.CreateAlloca(stackElementTy, nullptr, name);

				// Initialize type field to 0xFFFFFFFF (uninitialized marker) to avoid cleanup issues
				// when variable is declared in a conditional branch that isn't taken
				llvm::Value* typePtr = tmpBuilder.CreateStructGEP(stackElementTy, localAlloca, 1, name + "_init_type");
				tmpBuilder.CreateStore(tmpBuilder.getInt32(static_cast<uint32_t>(-1)), typePtr);
			}

			// Store in local variables map
			localVariables[name] = localAlloca;

			// Add debug info for the local variable
			if (debugInfoEnabled && debugBuilder && !debugScopeStack.empty() && stackElementDebugType) {
				// Get the file from the current scope (subprogram)
				llvm::DIFile* localFile = debugFile; // Default
				if (auto* subprog = llvm::dyn_cast<llvm::DISubprogram>(debugScopeStack.back())) {
					localFile = subprog->getFile();
				}

				// Determine the debug type based on type hints from function parameters
				// This allows the debugger to show the logical value (e.g., 42) instead of
				// the full qd_stack_element_t struct
				llvm::DIType* debugType = stackElementDebugType;
				auto typeHintIt = localVariableTypeHints.find(name);
				if (typeHintIt != localVariableTypeHints.end()) {
					const ValueKind kind = valueKind(typeHintIt->second);
					if (kind == ValueKind::Int && int64DebugType) {
						debugType = int64DebugType;
					} else if (kind == ValueKind::Float && floatDebugType) {
						debugType = floatDebugType;
					} else if (kind == ValueKind::Str && stringDebugType) {
						debugType = stringDebugType;
					}
					// For struct types, keep using stackElementDebugType
				} else if (currentFunctionIsIntegerOnly && int64DebugType) {
					// For integer-only functions, default untyped locals to int64
					debugType = int64DebugType;
				} else if (lastPushedType != LastPushedType::UNKNOWN) {
					// Infer type from the last pushed value (e.g., "42 -> x" means x is int)
					// Note: Strings are kept as structs because qd_string_t is a ref-counted struct,
					// not a plain char*, so displaying as char* shows garbage
					switch (lastPushedType) {
					case LastPushedType::INTEGER:
						if (int64DebugType) {
							debugType = int64DebugType;
						}
						break;
					case LastPushedType::FLOAT:
						if (floatDebugType) {
							debugType = floatDebugType;
						}
						break;
					// STRING intentionally not handled - keep as struct for accurate display
					default:
						break;
					}
				}

				// Create local variable debug info
				// The value union is at offset 0 of qd_stack_element_t, so for primitive types
				// we can use the same location but with the primitive type for cleaner display
				auto localVar = debugBuilder->createAutoVariable(debugScopeStack.back(), // Scope (current function)
						name,															 // Variable name
						localFile,														 // File
						static_cast<unsigned>(lineNum),									 // Line number
						debugType,														 // Type
						true															 // Always preserve
				);

				// Create expression based on whether variable is captured
				// For captured variables, the alloca holds a pointer to heap memory
				// We need DW_OP_deref to follow the pointer to the actual value
				llvm::DIExpression* expr;
				if (isCaptured) {
					// Captured variable: alloca -> heap pointer -> qd_stack_element_t -> value
					// Use DW_OP_deref to dereference the pointer stored in the alloca
					expr = debugBuilder->createExpression({llvm::dwarf::DW_OP_deref});
				} else {
					// Normal variable: alloca directly contains qd_stack_element_t
					expr = debugBuilder->createExpression();
				}

				// Insert declare to make it visible in debugger
				debugBuilder->insertDeclare(localAlloca, // Storage (the alloca)
						localVar,						 // Variable
						expr,							 // Expression
						llvm::DILocation::get(*context, static_cast<unsigned>(lineNum), 0, debugScopeStack.back()),
						builder->GetInsertBlock());
			}
		} else {
			// Variable already exists, reuse it
			localAlloca = it->second;
		}

		// Reset type tracking after local assignment to avoid type leakage
		lastPushedType = LastPushedType::UNKNOWN;

		// For indirect (captured) variables, load the actual storage pointer
		// localAlloca holds a pointer to heap memory, we need the heap memory address
		llvm::Value* storagePtr = localAlloca;
		bool isIndirect = indirectLocalVariables.find(name) != indirectLocalVariables.end();
		if (isIndirect) {
			storagePtr = builder->CreateLoad(ptrTy, localAlloca, name + "_storage");
		}

		// Fast path for integer-only functions with non-captured locals
		// Skip old value release (integers don't need release) and use inline pop
		if (currentFunctionIsIntegerOnly && !isCaptured && !isIndirect) {
			generateInlinePopIntToStorage(ctx, storagePtr);
			return;
		}

		popIntoSlot(storagePtr, name, ctx);

		// If we just constructed a struct, record its type for this local variable
		if (!lastStructConstructed.empty()) {
			localVariableStructTypes[name] = lastStructConstructed;
			lastStructConstructed.clear();
		} else if (!lastFieldAccessResultType.empty()) {
			// Also track struct type from field access results (e.g., c @v -> vptr where v is Vec3)
			localVariableStructTypes[name] = lastFieldAccessResultType;
			lastFieldAccessResultType.clear();
		}
		// NOTE: We do NOT retain when storing to a local.
		// Refcount management is handled by retaining when PUSHING a local to pass to a function,
		// and releasing when the function's local goes out of scope.
		// This correctly handles both owned structs (created locally) and borrowed structs
		// (received from function calls).

		// If the stored value was an anonymous function, create an alias for function pointer lookup
		// This allows nested anonymous functions to reference outer function pointer variables
		if (!lastGeneratedAnonFuncName.empty()) {
			auto anonFuncIt = userFunctions.find(lastGeneratedAnonFuncName);
			if (anonFuncIt != userFunctions.end()) {
				functionPointerAliases[name] = anonFuncIt->second;
			}
			lastGeneratedAnonFuncName.clear();
		}

		// If the stored value was a closure with captures, track it for cleanup
		if (lastGeneratedWasClosure) {
			closureVariables.insert(name);
			lastGeneratedWasClosure = false;
		}
	}

	LlvmGenerator::Impl::HiddenLocal LlvmGenerator::Impl::hideLocal(const std::string& name) {
		HiddenLocal hidden;
		hidden.local = localVariables.extract(name);
		hidden.nativeLocal = nativeLocalVariables.extract(name);
		hidden.capturedRef = capturedVariableRefs.extract(name);
		hidden.structType = localVariableStructTypes.extract(name);
		hidden.indirect = indirectLocalVariables.extract(name);
		hidden.closure = closureVariables.extract(name);
		return hidden;
	}

	// A local the body declared under the name goes out of scope with the loop, but what it
	// holds is released with the function's other locals: it stays in localVariables, under a
	// key no source name can match.
	void LlvmGenerator::Impl::restoreLocal(const std::string& name, HiddenLocal&& hidden) {
		HiddenLocal inner = hideLocal(name);
		if (inner.local) {
			const std::string key = name + "#" + std::to_string(loopShadowCounter++);
			inner.local.key() = key;
			localVariables.insert(std::move(inner.local));
			if (inner.indirect) {
				inner.indirect.value() = key;
				indirectLocalVariables.insert(std::move(inner.indirect));
			}
		}
		// Inserting an empty node does nothing
		localVariables.insert(std::move(hidden.local));
		nativeLocalVariables.insert(std::move(hidden.nativeLocal));
		capturedVariableRefs.insert(std::move(hidden.capturedRef));
		localVariableStructTypes.insert(std::move(hidden.structType));
		indirectLocalVariables.insert(std::move(hidden.indirect));
		closureVariables.insert(std::move(hidden.closure));
	}

	// Releases what a slot holds, if anything. qd_release_slot does the work, by the slot's type and
	// pointer kind; the inline test only saves the call for a number or an unset local (type -1).
	void LlvmGenerator::Impl::emitSlotRelease(llvm::Value* slot, const std::string& name) {
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
		llvm::BasicBlock* releaseBlock = llvm::BasicBlock::Create(*context, name + "_release", currentFn);
		llvm::BasicBlock* doneBlock = llvm::BasicBlock::Create(*context, name + "_released", currentFn);

		llvm::Value* typePtr = builder->CreateStructGEP(stackElementTy, slot, 1, name + "_type_ptr");
		llvm::Value* type = builder->CreateLoad(int32Ty, typePtr, name + "_type");
		llvm::Value* isPtr = builder->CreateICmpEQ(type, builder->getInt32(2), name + "_is_ptr"); // QD_STACK_TYPE_PTR
		llvm::Value* isStr = builder->CreateICmpEQ(type, builder->getInt32(3), name + "_is_str"); // QD_STACK_TYPE_STR
		builder->CreateCondBr(builder->CreateOr(isPtr, isStr, name + "_is_counted"), releaseBlock, doneBlock);

		builder->SetInsertPoint(releaseBlock);
		builder->CreateCall(releaseSlotFn, {slot});
		builder->CreateBr(doneBlock);

		builder->SetInsertPoint(doneBlock);
	}

	// Drops one reference to a capture block and frees it at zero, releasing whatever the element
	// held first. `elemPtr` points at the qd_stack_element_t; the refcount sits 8 bytes before it,
	// which is also the start of the malloc'd block. A null pointer means the declaration that
	// would have allocated the block never ran, so there is nothing to release.
	void LlvmGenerator::Impl::emitCaptureBlockRelease(llvm::Value* elemPtr, const std::string& name) {
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();

		llvm::BasicBlock* haveBlock = llvm::BasicBlock::Create(*context, name + "_cap_have", currentFn);
		llvm::BasicBlock* doneBlock = llvm::BasicBlock::Create(*context, name + "_cap_done", currentFn);
		llvm::Value* isNull =
				builder->CreateICmpEQ(elemPtr, llvm::Constant::getNullValue(ptrTy), name + "_cap_is_null");
		builder->CreateCondBr(isNull, doneBlock, haveBlock);

		builder->SetInsertPoint(haveBlock);
		llvm::Value* refCountPtr = builder->CreateGEP(builder->getInt8Ty(), elemPtr,
				builder->getInt64(static_cast<uint64_t>(-8)), name + "_cap_refcount_ptr");
		llvm::Value* refCount = builder->CreateLoad(int64Ty, refCountPtr, "cap_refcount");
		llvm::Value* newRefCount = builder->CreateSub(refCount, builder->getInt64(1), "cap_new_refcount");
		builder->CreateStore(newRefCount, refCountPtr);

		llvm::BasicBlock* freeCapBlock = llvm::BasicBlock::Create(*context, name + "_cap_free", currentFn);
		llvm::Value* shouldFree = builder->CreateICmpEQ(newRefCount, builder->getInt64(0), name + "_cap_should_free");
		builder->CreateCondBr(shouldFree, freeCapBlock, doneBlock);

		// Release the value the element held before the block goes away.
		builder->SetInsertPoint(freeCapBlock);
		emitSlotRelease(elemPtr, name + "_cap");
		builder->CreateCall(freeFn, {refCountPtr});
		builder->CreateBr(doneBlock);

		builder->SetInsertPoint(doneBlock);
	}

	void LlvmGenerator::Impl::generateLocalCleanup() {
		// Release what each local still holds
		for (const auto& pair : localVariables) {
			const std::string& varName = pair.first;
			llvm::AllocaInst* localAlloca = pair.second;

			// Handle heap-allocated captured variables - drop this slot's reference.
			// Closures that captured the block keep it alive until they are released.
			if (indirectLocalVariables.find(varName) != indirectLocalVariables.end()) {
				llvm::Value* heapPtr = builder->CreateLoad(ptrTy, localAlloca, varName + "_heap_cleanup");
				emitCaptureBlockRelease(heapPtr, varName);
				continue;
			}

			emitSlotRelease(localAlloca, varName + "_cleanup");
		}
	}

	void LlvmGenerator::Impl::collectAllCapturesFromAST(IAstNode* node, std::set<std::string>& captures) {
		// Recursively scan AST to find all variables captured by any anonymous functions
		// This is used to identify which variables need heap allocation for escaped closures
		if (!node) {
			return;
		}

		// If this is an anonymous function, add its captured variables
		if (node->type() == IAstNode::Type::ANONYMOUS_FUNCTION) {
			AstNodeAnonymousFunction* anonFunc = static_cast<AstNodeAnonymousFunction*>(node);
			const auto& capturedVars = anonFunc->capturedVariables();
			for (const std::string& varName : capturedVars) {
				captures.insert(varName);
			}
			// Also scan the body of the anonymous function for nested closures
			if (anonFunc->body()) {
				collectAllCapturesFromAST(anonFunc->body(), captures);
			}
			return;
		}

		// Recursively scan all children
		for (auto* child : node->children()) {
			collectAllCapturesFromAST(child, captures);
		}
	}

} // namespace Qd
