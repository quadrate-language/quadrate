#include "generator_impl.h"

#include <optional>

namespace Qd {

	// The arms share the stack from before the branch as a prefix, so they line up from the
	// bottom. The semantic validator rejects arms that leave different depths, so reaching
	// here with them means the two models disagree, which is worth failing on: truncating
	// to the shallower arm used to phi the bottom of one arm's group against the top of the
	// other's.
	void LlvmGenerator::Impl::mergeArmStacks(const std::vector<ArmExit>& arms, const char* construct, size_t line) {
		if (arms.empty()) {
			// Closing the block stops generateNode there: dead code has no stack to generate from,
			// and its `break`s and loop ends would wire whatever it had into live PHIs.
			builder->CreateUnreachable();
			return;
		}

		size_t mergeSize = arms[0].second.size();
		bool sameDepth = true;
		for (const auto& arm : arms) {
			sameDepth = sameDepth && arm.second.size() == mergeSize;
			mergeSize = std::min(mergeSize, arm.second.size());
		}
		if (!sameDepth) {
			std::cerr << "quadc: error: internal: " << construct << " arms leave the stack at different depths (";
			for (size_t i = 0; i < arms.size(); i++) {
				std::cerr << (i ? ", " : "") << arms[i].second.size();
			}
			std::cerr << ")";
			if (line > 0) {
				std::cerr << " at line " << line;
			}
			std::cerr << std::endl;
			compilationFailed = true;
		}

		mergeExitStacks(arms, mergeSize, "merge");
	}

	// An exit may be shallower than `depth`; the PHI needs a value for every edge, so a missing
	// slot is zero there.
	void LlvmGenerator::Impl::mergeExitStacks(const std::vector<ArmExit>& exits, size_t depth, const char* name) {
		std::vector<llvm::Value*> merged;
		for (size_t slot = 0; slot < depth; slot++) {
			llvm::Value* first = nullptr;
			bool allSame = true;
			for (const auto& [block, stack] : exits) {
				llvm::Value* value = slot < stack.size() ? stack[slot] : nullptr;
				allSame = allSame && value != nullptr && (first == nullptr || value == first);
				first = first != nullptr ? first : value;
			}
			if (allSame) {
				merged.push_back(first);
				continue;
			}
			auto* phi = builder->CreatePHI(first->getType(), static_cast<unsigned>(exits.size()), name);
			for (const auto& [block, stack] : exits) {
				phi->addIncoming(slotOrZero(stack, slot, first->getType()), block);
			}
			merged.push_back(phi);
		}
		compileTimeStack = std::move(merged);
	}

	llvm::Value* LlvmGenerator::Impl::zeroOf(llvm::Type* type) {
		return llvm::Constant::getNullValue(type);
	}

	llvm::Value* LlvmGenerator::Impl::slotOrZero(
			const std::vector<llvm::Value*>& stack, size_t slot, llvm::Type* type) {
		if (slot >= stack.size()) {
			return zeroOf(type);
		}
		if (stack[slot]->getType() != type) {
			nativeTypeClash = true;
			return zeroOf(type); // keeps the PHI well formed until the body is dropped
		}
		return stack[slot];
	}

	std::vector<llvm::PHINode*> LlvmGenerator::Impl::beginStackPhis(llvm::BasicBlock* preBB, const char* name) {
		std::vector<llvm::PHINode*> phis;
		for (auto& value : compileTimeStack) {
			auto* phi = builder->CreatePHI(value->getType(), 2, name);
			phi->addIncoming(value, preBB);
			phis.push_back(phi);
			value = phi;
		}
		return phis;
	}

	void LlvmGenerator::Impl::addStackBackEdge(const std::vector<llvm::PHINode*>& phis, const ArmExit& from) {
		for (size_t i = 0; i < phis.size(); i++) {
			phis[i]->addIncoming(slotOrZero(from.second, i, phis[i]->getType()), from.first);
		}
	}

	void LlvmGenerator::Impl::generateIf(AstNodeIfStatement* ifStmt, llvm::Value* ctx) {
		// Compile-time stack path
		if (useCompileTimeStack) {
			llvm::Function* currentFn = builder->GetInsertBlock()->getParent();

			llvm::BasicBlock* thenBB = llvm::BasicBlock::Create(*context, "if.then", currentFn);
			llvm::BasicBlock* elseBB =
					ifStmt->elseBody() ? llvm::BasicBlock::Create(*context, "if.else", currentFn) : nullptr;
			llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(*context, "if.merge", currentFn);

			// Pop condition from compile-time stack
			llvm::Value* condition = compileTimeStack.back();
			compileTimeStack.pop_back();
			auto isTrue = builder->CreateICmpNE(condition, builder->getInt64(0), "is_true");

			// Remember the block where the branch is emitted (needed as else predecessor when no else block)
			llvm::BasicBlock* condBlock = builder->GetInsertBlock();

			if (elseBB) {
				builder->CreateCondBr(isTrue, thenBB, elseBB);
			} else {
				builder->CreateCondBr(isTrue, thenBB, mergeBB);
			}

			// Save compile-time stack state before then block
			auto savedStack = compileTimeStack;

			// Generate then block
			builder->SetInsertPoint(thenBB);
			if (ifStmt->thenBody()) {
				generateNode(ifStmt->thenBody(), ctx);
			}
			auto thenStack = compileTimeStack;
			llvm::BasicBlock* thenExitBlock = builder->GetInsertBlock();
			bool thenTerminated = isTerminated(thenExitBlock);
			if (!thenTerminated) {
				builder->CreateBr(mergeBB);
			}

			// Generate else block
			llvm::BasicBlock* elseExitBlock = condBlock; // Default: condition block (no else)
			auto elseStack = savedStack;				 // Default: unchanged if no else
			bool elseTerminated = false;
			if (elseBB) {
				compileTimeStack = savedStack;
				builder->SetInsertPoint(elseBB);
				if (ifStmt->elseBody()) {
					generateNode(ifStmt->elseBody(), ctx);
				}
				elseStack = compileTimeStack;
				elseExitBlock = builder->GetInsertBlock();
				elseTerminated = isTerminated(elseExitBlock);
				if (!elseTerminated) {
					builder->CreateBr(mergeBB);
				}
			}

			builder->SetInsertPoint(mergeBB);
			std::vector<ArmExit> arms;
			if (!thenTerminated) {
				arms.emplace_back(thenExitBlock, thenStack);
			}
			if (!elseTerminated) {
				arms.emplace_back(elseExitBlock, elseStack);
			}
			mergeArmStacks(arms, "if/else", ifStmt->line());

			return;
		}

		// Get current function
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();

		// Create basic blocks
		llvm::BasicBlock* underflowBB = llvm::BasicBlock::Create(*context, "if.underflow", currentFn);
		llvm::BasicBlock* popBB = llvm::BasicBlock::Create(*context, "if.pop", currentFn);
		llvm::BasicBlock* thenBB = llvm::BasicBlock::Create(*context, "if.then", currentFn);
		llvm::BasicBlock* elseBB =
				ifStmt->elseBody() ? llvm::BasicBlock::Create(*context, "if.else", currentFn) : nullptr;
		llvm::BasicBlock* mergeBB = llvm::BasicBlock::Create(*context, "if.merge", currentFn);

		// Inline pop for condition - direct stack access for performance
		// ctx is a pointer to a struct with first field being qd_stack* st
		llvm::Value* stPtr = builder->CreateStructGEP(contextStructTy, ctx, 0, "st_ptr");
		llvm::Value* st = builder->CreateLoad(ptrTy, stPtr, "st");

		llvm::Value* sizePtr = builder->CreateStructGEP(stackStructTy, st, 2, "size_ptr");
		llvm::Value* size = builder->CreateLoad(int64Ty, sizePtr, "size");

		// Check for stack underflow before popping
		llvm::Value* isEmpty = builder->CreateICmpEQ(size, builder->getInt64(0), "is_empty");
		builder->CreateCondBr(isEmpty, underflowBB, popBB);

		// Generate underflow error block
		builder->SetInsertPoint(underflowBB);
		emitFatalError(ctx, "Fatal error in if: Stack underflow (requires 1 value for condition)\n");

		// Continue with normal pop in popBB
		builder->SetInsertPoint(popBB);

		llvm::Value* dataPtr = builder->CreateStructGEP(stackStructTy, st, 0, "data_ptr");
		llvm::Value* data = builder->CreateLoad(ptrTy, dataPtr, "data");

		// Access top element value directly: data[size-1].value
		llvm::Value* topIdx = builder->CreateSub(size, builder->getInt64(1), "top_idx");
		llvm::Value* topElemPtr = builder->CreateGEP(stackElementTy, data, topIdx, "top_elem");
		llvm::Value* valuePtr = builder->CreateStructGEP(stackElementTy, topElemPtr, 0, "value_ptr");
		llvm::Value* value64 = builder->CreateLoad(int64Ty, valuePtr, "value64");

		// Decrement size (inline pop)
		llvm::Value* newSize = builder->CreateSub(size, builder->getInt64(1), "new_size");
		builder->CreateStore(newSize, sizePtr);

		// Check if condition is non-zero (compare full i64, not truncated i32)
		auto isTrue = builder->CreateICmpNE(value64, builder->getInt64(0), "is_true");

		// Branch based on condition
		if (elseBB) {
			builder->CreateCondBr(isTrue, thenBB, elseBB);
		} else {
			builder->CreateCondBr(isTrue, thenBB, mergeBB);
		}

		// Generate then block
		builder->SetInsertPoint(thenBB);
		if (ifStmt->thenBody()) {
			generateNode(ifStmt->thenBody(), ctx);
		}
		// Only add branch if block doesn't already have a terminator
		llvm::BasicBlock* thenBlock = builder->GetInsertBlock();
		if (thenBlock != nullptr && !isTerminated(thenBlock)) {
			builder->CreateBr(mergeBB);
		}

		// Generate else block if present
		if (elseBB) {
			builder->SetInsertPoint(elseBB);
			if (ifStmt->elseBody()) {
				generateNode(ifStmt->elseBody(), ctx);
			}
			// Only add branch if block doesn't already have a terminator
			llvm::BasicBlock* elseBlock = builder->GetInsertBlock();
			if (elseBlock != nullptr && !isTerminated(elseBlock)) {
				builder->CreateBr(mergeBB);
			}
		}

		// Continue in merge block
		builder->SetInsertPoint(mergeBB);
	}

	void LlvmGenerator::Impl::generateFor(AstNodeForStatement* forStmt, llvm::Value* ctx) {
		const ForBounds bounds = popForBounds(forStmt, ctx);
		emitStepZeroCheck(bounds, ctx);
		if (useCompileTimeStack) {
			generateForNative(forStmt, bounds, ctx);
		} else {
			generateForOnStack(forStmt, bounds, ctx);
		}
	}

	// The step of a `for` when it is an integer literal: the node right before the loop
	static std::optional<int64_t> literalStep(const AstNodeForStatement* forStmt) {
		const IAstNode* block = forStmt->parent();
		if (block == nullptr) {
			return std::nullopt;
		}
		const IAstNode* previous = nullptr;
		for (size_t i = 0; i < block->childCount(); i++) {
			const IAstNode* child = block->child(i);
			if (child != forStmt) {
				previous = child;
				continue;
			}
			if (previous == nullptr || previous->type() != IAstNode::Type::LITERAL) {
				return std::nullopt;
			}
			const auto* literal = static_cast<const AstNodeLiteral*>(previous);
			int64_t value = 0;
			if (literal->literalType() != AstNodeLiteral::LiteralType::INTEGER ||
					!parseIntegerLiteral(literal->value(), value)) {
				return std::nullopt;
			}
			return value;
		}
		return std::nullopt;
	}

	// A step of 0 would never reach the end, so it is a fatal error, whatever the range
	void LlvmGenerator::Impl::emitStepZeroCheck(const ForBounds& bounds, llvm::Value* ctx) {
		llvm::Value* isZero;
		if (bounds.step->getType()->isDoubleTy()) {
			isZero = builder->CreateFCmpOEQ(bounds.step, zeroOf(builder->getDoubleTy()), "step_is_zero");
		} else {
			isZero = builder->CreateICmpEQ(bounds.step, builder->getInt64(0), "step_is_zero");
		}
		if (bounds.isFloatLoop != nullptr) {
			llvm::Value* isZeroFloat =
					builder->CreateFCmpOEQ(bounds.stepFloat, zeroOf(builder->getDoubleTy()), "step_is_zero_f");
			isZero = builder->CreateSelect(bounds.isFloatLoop, isZeroFloat, isZero, "step_is_zero_sel");
		}
		if (auto* known = llvm::dyn_cast<llvm::ConstantInt>(isZero); known != nullptr && known->isZero()) {
			return;
		}
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
		llvm::BasicBlock* zeroBB = llvm::BasicBlock::Create(*context, "for.stepzero", currentFn);
		llvm::BasicBlock* okBB = llvm::BasicBlock::Create(*context, "for.stepok", currentFn);
		builder->CreateCondBr(isZero, zeroBB, okBB);
		builder->SetInsertPoint(zeroBB);
		emitFatalError(ctx, "Fatal error in for: The step is 0, so the loop would never end\n");
		builder->SetInsertPoint(okBB);
	}

	LlvmGenerator::Impl::ForStep LlvmGenerator::Impl::advanceIterator(llvm::Value* iterator, llvm::Value* step) {
		// The body ran with the iterator short of the end, so there is room for one more
		if (auto* known = llvm::dyn_cast<llvm::ConstantInt>(step);
				known != nullptr && (known->isOne() || known->isMinusOne())) {
			return {builder->CreateAdd(iterator, step, "next_i"), nullptr};
		}
		llvm::Value* sum = builder->CreateBinaryIntrinsic(llvm::Intrinsic::sadd_with_overflow, iterator, step);
		return {builder->CreateExtractValue(sum, 0, "next_i"), builder->CreateExtractValue(sum, 1, "next_overflows")};
	}

	LlvmGenerator::Impl::ForBounds LlvmGenerator::Impl::popForBounds(
			const AstNodeForStatement* forStmt, llvm::Value* ctx) {
		ForBounds bounds;

		// Compile-time stack path: pop start/end/step from compile-time stack
		if (useCompileTimeStack) {
			bounds.step = compileTimeStack.back();
			compileTimeStack.pop_back();
			bounds.end = compileTimeStack.back();
			compileTimeStack.pop_back();
			bounds.start = compileTimeStack.back();
			compileTimeStack.pop_back();
			// One float makes the loop a float one
			if (bounds.start->getType()->isDoubleTy() || bounds.end->getType()->isDoubleTy() ||
					bounds.step->getType()->isDoubleTy()) {
				bounds.start = asNativeType(bounds.start, NativeParamType::F64);
				bounds.end = asNativeType(bounds.end, NativeParamType::F64);
				bounds.step = asNativeType(bounds.step, NativeParamType::F64);
			}
		} else if (currentFunctionIsIntegerOnly) {
			// Fast path for integer-only functions: inline pops, no type checking
			// Pop start, end, step directly as integers (in reverse order: step, end, start)
			bounds.step = generateInlinePopInt(ctx);
			bounds.end = generateInlinePopInt(ctx);
			bounds.start = generateInlinePopInt(ctx);
		} else {
			auto sa = getStackAccess(ctx);
			llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
			auto require = [&](llvm::Value* holds, const std::string& name, const char* message) {
				llvm::BasicBlock* failedBB = llvm::BasicBlock::Create(*context, "for." + name, currentFn);
				llvm::BasicBlock* okBB = llvm::BasicBlock::Create(*context, "for." + name + ".ok", currentFn);
				builder->CreateCondBr(holds, okBB, failedBB);
				builder->SetInsertPoint(failedBB);
				emitFatalError(ctx, message);
				builder->SetInsertPoint(okBB);
			};
			require(builder->CreateICmpUGE(sa.size, builder->getInt64(3), "has_bounds"), "underflow",
					"Fatal error in for: Stack underflow (requires a start, an end and a step)\n");

			// Slot layout: { value, i32 type, i8 tainted, i8 ptr_kind }, the value being the bits of
			// an int or a double as the type says: 0=INT, 1=FLOAT
			struct Bound {
				llvm::Value* bits;
				llvm::Value* type;
			};

			auto readBound = [&](uint64_t fromTop, const std::string& name) {
				llvm::Value* index = builder->CreateSub(sa.size, builder->getInt64(fromTop), name + "_idx");
				llvm::Value* slot = builder->CreateGEP(stackElementTy, sa.data, index, name + "_slot");
				llvm::Value* valuePtr = builder->CreateStructGEP(stackElementTy, slot, 0, name + "_value_ptr");
				llvm::Value* typePtr = builder->CreateStructGEP(stackElementTy, slot, 1, name + "_type_ptr");
				return Bound{builder->CreateLoad(int64Ty, valuePtr, name + "_bits"),
						builder->CreateLoad(int32Ty, typePtr, name + "_type")};
			};
			const Bound start = readBound(3, "start");
			const Bound end = readBound(2, "end");
			const Bound step = readBound(1, "step");

			// Or'ed together, the types are 0 for three ints, 1 when there is a float among numbers,
			// and more when anything else is there: a value of a type the checker did not know
			llvm::Value* types = builder->CreateOr(builder->CreateOr(start.type, end.type), step.type, "bound_types");
			require(builder->CreateICmpULE(types, builder->getInt32(1), "bounds_are_numbers"), "type",
					"Fatal error in for: Type error (expected an i64 or f64 start, end and step)\n");
			builder->CreateStore(builder->CreateSub(sa.size, builder->getInt64(3), "new_size"), sa.sizePtr);

			auto asFloat = [&](const Bound& bound, const std::string& name) {
				llvm::Type* doubleTy = builder->getDoubleTy();
				return builder->CreateSelect(
						builder->CreateICmpEQ(bound.type, builder->getInt32(1), name + "_is_float"),
						builder->CreateBitCast(bound.bits, doubleTy, name + "_as_float"),
						builder->CreateSIToFP(bound.bits, doubleTy, name + "_int_to_float"), name + "_f");
			};
			bounds.start = start.bits;
			bounds.end = end.bits;
			bounds.step = step.bits;
			bounds.startFloat = asFloat(start, "start");
			bounds.endFloat = asFloat(end, "end");
			bounds.stepFloat = asFloat(step, "step");
			// One float makes the loop a float one, as on the compile-time-stack path
			bounds.isFloatLoop = builder->CreateICmpNE(types, builder->getInt32(0), "is_float_loop");
		}

		// A literal step is what was just popped. Known here, it settles the direction, and lets a
		// step of 1 do without the overflow check.
		if (!useCompileTimeStack) {
			if (const std::optional<int64_t> literal = literalStep(forStmt)) {
				bounds.step = builder->getInt64(static_cast<uint64_t>(*literal));
				if (bounds.stepFloat != nullptr) {
					bounds.stepFloat = llvm::ConstantFP::get(builder->getDoubleTy(), static_cast<double>(*literal));
				}
			}
		}

		return bounds;
	}

	void LlvmGenerator::Impl::generateForNative(
			AstNodeForStatement* forStmt, const ForBounds& bounds, llvm::Value* ctx) {
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();

		// Create basic blocks
		llvm::BasicBlock* loopHeaderBB = llvm::BasicBlock::Create(*context, "for.header", currentFn);
		llvm::BasicBlock* loopBodyBB = llvm::BasicBlock::Create(*context, "for.body", currentFn);
		llvm::BasicBlock* loopIncBB = llvm::BasicBlock::Create(*context, "for.inc", currentFn);
		llvm::BasicBlock* loopExitBB = llvm::BasicBlock::Create(*context, "for.exit", currentFn);

		llvm::BasicBlock* preBB = builder->GetInsertBlock();
		builder->CreateBr(loopHeaderBB);

		// Loop header: create iterator PHI + stack PHIs
		builder->SetInsertPoint(loopHeaderBB);
		llvm::PHINode* iterVar = builder->CreatePHI(bounds.start->getType(), 2, "i");
		iterVar->addIncoming(bounds.start, preBB);

		// A PHI for each compile-time stack position
		const auto stackPHIs = beginStackPhis(preBB, "stk");
		const std::vector<llvm::Value*> headerStack = compileTimeStack;

		// Loop condition (type-aware for int/float iterators)
		llvm::Value* stepIsNegative;
		llvm::Value* condPositive;
		llvm::Value* condNegative;
		if (bounds.start->getType()->isDoubleTy()) {
			stepIsNegative =
					builder->CreateFCmpOLT(bounds.step, llvm::ConstantFP::get(builder->getDoubleTy(), 0.0), "step_neg");
			condPositive = builder->CreateFCmpOLT(iterVar, bounds.end, "cmp_pos");
			condNegative = builder->CreateFCmpOGT(iterVar, bounds.end, "cmp_neg");
		} else {
			stepIsNegative = builder->CreateICmpSLT(bounds.step, builder->getInt64(0), "step_neg");
			condPositive = builder->CreateICmpSLT(iterVar, bounds.end, "cmp_pos");
			condNegative = builder->CreateICmpSGT(iterVar, bounds.end, "cmp_neg");
		}
		auto cond = builder->CreateSelect(stepIsNegative, condNegative, condPositive, "cmp");

		llvm::MDBuilder mdBuilder(*context);
		llvm::MDNode* branchWeights = mdBuilder.createBranchWeights(1000, 1);
		auto* br = builder->CreateCondBr(cond, loopBodyBB, loopExitBB);
		br->setMetadata(llvm::LLVMContext::MD_prof, branchWeights);

		// Loop body
		builder->SetInsertPoint(loopBodyBB);

		// Push loop context for break/continue
		loopStack.push_back({loopExitBB, loopIncBB, {}, {}});

		// Register iterator variable
		const std::string& iterName = forStmt->iteratorName();
		llvm::Value* prevIterVar = nullptr;
		auto prevIt = iteratorVars.find(iterName);
		if (prevIt != iteratorVars.end()) {
			prevIterVar = prevIt->second;
		}
		iteratorVars[iterName] = iterVar;
		HiddenLocal hiddenLocal = hideLocal(iterName);

		if (forStmt->body()) {
			generateNode(forStmt->body(), ctx);
		}

		restoreLocal(iterName, std::move(hiddenLocal));

		// Restore iterator
		if (prevIterVar) {
			iteratorVars[iterName] = prevIterVar;
		} else {
			iteratorVars.erase(iterName);
		}

		llvm::BasicBlock* bodyEndBlock = builder->GetInsertBlock();
		const bool bodyFallsThrough = bodyEndBlock != nullptr && !isTerminated(bodyEndBlock);

		if (bodyFallsThrough && compileTimeStack.size() > headerStack.size()) {
			for (size_t i = headerStack.size(); i < compileTimeStack.size(); i++) {
				llvm::Value* val = compileTimeStack[i];
				if (val->getType()->isDoubleTy()) {
					generateInlinePushFloatValue(ctx, val);
				} else {
					generateInlinePushIntValue(ctx, val);
				}
			}
			// Trim compile-time stack back to the depth at the header
			compileTimeStack.resize(headerStack.size());
		}

		// The edges into the increment: the end of the body, unless it diverges, then each
		// `continue`. With none of them the block is dead, and the header's stack, which has the
		// types its PHIs need, serves for it.
		if (bodyFallsThrough) {
			bodyEndBlock = builder->GetInsertBlock(); // The spill may have opened new blocks
			builder->CreateBr(loopIncBB);
		}

		const LoopContext loop = std::move(loopStack.back());
		loopStack.pop_back();

		std::vector<ArmExit> incEdges;
		if (bodyFallsThrough) {
			incEdges.emplace_back(bodyEndBlock, compileTimeStack);
		} else if (loop.continues.empty()) {
			incEdges.emplace_back(loopHeaderBB, headerStack);
		}
		incEdges.insert(incEdges.end(), loop.continues.begin(), loop.continues.end());

		// Loop increment
		builder->SetInsertPoint(loopIncBB);

		std::vector<llvm::Value*> incStack;
		for (size_t i = 0; i < stackPHIs.size(); i++) {
			llvm::Type* type = stackPHIs[i]->getType();
			if (incEdges.size() == 1) {
				incStack.push_back(slotOrZero(incEdges[0].second, i, type));
				continue;
			}
			auto* phi = builder->CreatePHI(type, static_cast<unsigned>(incEdges.size()), "cont.merge");
			for (const auto& [block, stack] : incEdges) {
				phi->addIncoming(slotOrZero(stack, i, type), block);
			}
			incStack.push_back(phi);
		}

		llvm::Value* nextIter;
		llvm::Value* overflows = nullptr;
		if (iterVar->getType()->isDoubleTy()) {
			nextIter = builder->CreateFAdd(iterVar, bounds.step, "next_i");
		} else {
			const ForStep next = advanceIterator(iterVar, bounds.step);
			nextIter = next.value;
			overflows = next.overflows;
		}
		iterVar->addIncoming(nextIter, loopIncBB);

		addStackBackEdge(stackPHIs, {loopIncBB, incStack});
		if (overflows != nullptr) {
			builder->CreateCondBr(overflows, loopExitBB, loopHeaderBB);
		} else {
			builder->CreateBr(loopHeaderBB);
		}

		// Exit block
		builder->SetInsertPoint(loopExitBB);

		// The range running out leaves the header's stack, and each `break` its own
		std::vector<ArmExit> exits{{loopHeaderBB, headerStack}};
		if (overflows != nullptr) {
			exits.emplace_back(loopIncBB, incStack);
		}
		exits.insert(exits.end(), loop.breaks.begin(), loop.breaks.end());
		mergeExitStacks(exits, headerStack.size(), "exit.stk");
	}

	void LlvmGenerator::Impl::generateForOnStack(
			AstNodeForStatement* forStmt, const ForBounds& bounds, llvm::Value* ctx) {
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();

		// Create basic blocks
		llvm::BasicBlock* loopHeaderBB = llvm::BasicBlock::Create(*context, "for.header", currentFn);
		llvm::BasicBlock* loopBodyBB = llvm::BasicBlock::Create(*context, "for.body", currentFn);
		llvm::BasicBlock* loopIncBB = llvm::BasicBlock::Create(*context, "for.inc", currentFn);
		llvm::BasicBlock* loopExitBB = llvm::BasicBlock::Create(*context, "for.exit", currentFn);

		// Remember the predecessor block for PHI node
		llvm::BasicBlock* preBB = builder->GetInsertBlock();

		// Jump to loop header
		builder->CreateBr(loopHeaderBB);

		// Loop header: check condition
		builder->SetInsertPoint(loopHeaderBB);
		llvm::PHINode* iterVar = builder->CreatePHI(int64Ty, 2, "i");
		iterVar->addIncoming(bounds.start, preBB);

		// A float iterator alongside the integer one, advanced in step with it.
		// Both are live; which one the condition and the body read is settled by
		// the bounds' type tags, runtime values here.
		llvm::PHINode* iterFloatVar = nullptr;
		if (bounds.isFloatLoop != nullptr) {
			iterFloatVar = builder->CreatePHI(builder->getDoubleTy(), 2, "x");
			iterFloatVar->addIncoming(bounds.startFloat, preBB);
		}

		// Check if step is negative to determine comparison direction
		auto stepIsNegative = builder->CreateICmpSLT(bounds.step, builder->getInt64(0), "step_neg");
		auto condPositive = builder->CreateICmpSLT(iterVar, bounds.end, "cmp_pos");
		auto condNegative = builder->CreateICmpSGT(iterVar, bounds.end, "cmp_neg");
		llvm::Value* cond = builder->CreateSelect(stepIsNegative, condNegative, condPositive, "cmp");

		if (iterFloatVar != nullptr) {
			llvm::Value* zero = llvm::ConstantFP::get(builder->getDoubleTy(), 0.0);
			auto stepIsNegativeF = builder->CreateFCmpOLT(bounds.stepFloat, zero, "step_neg_f");
			auto condPositiveF = builder->CreateFCmpOLT(iterFloatVar, bounds.endFloat, "cmp_pos_f");
			auto condNegativeF = builder->CreateFCmpOGT(iterFloatVar, bounds.endFloat, "cmp_neg_f");
			auto condF = builder->CreateSelect(stepIsNegativeF, condNegativeF, condPositiveF, "cmp_f");
			cond = builder->CreateSelect(bounds.isFloatLoop, condF, cond, "cmp_sel");
		}

		// Add branch weights: loop body is likely (1000), exit is unlikely (1)
		llvm::MDBuilder mdBuilder(*context);
		llvm::MDNode* branchWeights = mdBuilder.createBranchWeights(1000, 1);
		auto* br = builder->CreateCondBr(cond, loopBodyBB, loopExitBB);
		br->setMetadata(llvm::LLVMContext::MD_prof, branchWeights);

		// Loop body
		builder->SetInsertPoint(loopBodyBB);

		// Push loop context for break/continue
		loopStack.push_back({loopExitBB, loopIncBB, {}, {}});

		// Push defer scope for this loop - defers will be generated at end of iteration
		llvm::BasicBlock* enclosingReturnBlock = enterDeferScope();

		// Register the iterator variable with its name
		const std::string& iterName = forStmt->iteratorName();
		llvm::Value* prevIterVar = nullptr;
		auto prevIt = iteratorVars.find(iterName);
		if (prevIt != iteratorVars.end()) {
			prevIterVar = prevIt->second; // Save previous value for restoration
		}
		iteratorVars[iterName] = iterVar;
		HiddenLocal hiddenLocal = hideLocal(iterName);

		// The float half is registered under the same name, and *unregistered*
		// when this loop has none: an integer loop nested inside a float one
		// reusing the name must not read the outer loop's float iterator.
		bool hadPrevFloatIter = false;
		FloatIterator prevFloatIter{nullptr, nullptr};
		auto prevFloatIt = iteratorFloatVars.find(iterName);
		if (prevFloatIt != iteratorFloatVars.end()) {
			hadPrevFloatIter = true;
			prevFloatIter = prevFloatIt->second;
		}
		if (iterFloatVar != nullptr) {
			iteratorFloatVars[iterName] = FloatIterator{iterFloatVar, bounds.isFloatLoop};
		} else {
			iteratorFloatVars.erase(iterName);
		}

		if (forStmt->body()) {
			generateNode(forStmt->body(), ctx);
		}

		// Generate defer execution code at end of loop body
		// This code will execute at runtime for each iteration.
		// Emitted before the iterator is restored: a defer body is part of the loop body and may
		// reference the iterator, so it has to still be in scope here.
		emitDeferScope(ctx);

		// The same defers for a `return`, `?` or `panic` in the body; pops the scope
		leaveDeferScope(enclosingReturnBlock, ctx);

		restoreLocal(iterName, std::move(hiddenLocal));

		// Restore previous iterator value (for nested loops with same name)
		if (prevIterVar) {
			iteratorVars[iterName] = prevIterVar;
		} else {
			iteratorVars.erase(iterName);
		}
		if (hadPrevFloatIter) {
			iteratorFloatVars[iterName] = prevFloatIter;
		} else {
			iteratorFloatVars.erase(iterName);
		}

		// Only add branch if block doesn't already have a terminator
		llvm::BasicBlock* loopBodyBlock = builder->GetInsertBlock();
		if (loopBodyBlock != nullptr && !isTerminated(loopBodyBlock)) {
			builder->CreateBr(loopIncBB);
		}

		loopStack.pop_back();

		// Loop increment
		builder->SetInsertPoint(loopIncBB);
		const ForStep next = advanceIterator(iterVar, bounds.step);
		llvm::Value* overflows = next.overflows;
		iterVar->addIncoming(next.value, loopIncBB);
		if (iterFloatVar != nullptr) {
			auto nextIterFloat = builder->CreateFAdd(iterFloatVar, bounds.stepFloat, "next_x");
			iterFloatVar->addIncoming(nextIterFloat, loopIncBB);
			// The integer half of a float loop counts nothing
			if (overflows != nullptr) {
				overflows = builder->CreateSelect(bounds.isFloatLoop, builder->getFalse(), overflows, "next_ends");
			}
		}
		if (overflows != nullptr) {
			builder->CreateCondBr(overflows, loopExitBB, loopHeaderBB);
		} else {
			builder->CreateBr(loopHeaderBB);
		}

		// Continue after loop
		builder->SetInsertPoint(loopExitBB);
	}

	void LlvmGenerator::Impl::generateLoop(AstNodeLoopStatement* loopStmt, llvm::Value* ctx) {
		// Get current function
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();

		// Compile-time stack path
		if (useCompileTimeStack) {
			llvm::BasicBlock* loopBodyBB = llvm::BasicBlock::Create(*context, "loop.body", currentFn);
			llvm::BasicBlock* loopExitBB = llvm::BasicBlock::Create(*context, "loop.exit", currentFn);

			llvm::BasicBlock* preBB = builder->GetInsertBlock();
			builder->CreateBr(loopBodyBB);

			// Loop body with stack PHIs
			builder->SetInsertPoint(loopBodyBB);
			const auto stackPHIs = beginStackPhis(preBB, "loop.stk");

			loopStack.push_back({loopExitBB, loopBodyBB, {}, {}});

			if (loopStmt->body()) {
				generateNode(loopStmt->body(), ctx);
			}

			llvm::BasicBlock* bodyEndBlock = builder->GetInsertBlock();
			if (bodyEndBlock != nullptr && !isTerminated(bodyEndBlock)) {
				builder->CreateBr(loopBodyBB);
				addStackBackEdge(stackPHIs, {bodyEndBlock, compileTimeStack});
			}

			const LoopContext loop = std::move(loopStack.back());
			loopStack.pop_back();
			for (const auto& edge : loop.continues) {
				addStackBackEdge(stackPHIs, edge);
			}

			// Exit block - only reached via break
			builder->SetInsertPoint(loopExitBB);

			if (loop.breaks.empty()) {
				// The loop never exits, so nothing after it runs
				builder->CreateUnreachable();
			} else {
				size_t depth = 0;
				for (const auto& [block, stack] : loop.breaks) {
					depth = std::max(depth, stack.size());
				}
				mergeExitStacks(loop.breaks, depth, "loop.exit.stk");
			}

			return;
		}

		// Create basic blocks
		llvm::BasicBlock* loopBodyBB = llvm::BasicBlock::Create(*context, "loop.body", currentFn);
		llvm::BasicBlock* loopExitBB = llvm::BasicBlock::Create(*context, "loop.exit", currentFn);

		// Jump to loop body
		builder->CreateBr(loopBodyBB);

		// Loop body
		builder->SetInsertPoint(loopBodyBB);

		// Push loop context for break/continue
		loopStack.push_back({loopExitBB, loopBodyBB, {}, {}});

		// Push defer scope for this loop iteration
		llvm::BasicBlock* enclosingReturnBlock = enterDeferScope();

		if (loopStmt->body()) {
			generateNode(loopStmt->body(), ctx);
		}

		// Generate defer execution code at end of loop body
		emitDeferScope(ctx);

		// The same defers for a `return`, `?` or `panic` in the body; pops the scope
		leaveDeferScope(enclosingReturnBlock, ctx);

		// Only add branch if block doesn't already have a terminator
		llvm::BasicBlock* loopBlock = builder->GetInsertBlock();
		if (loopBlock != nullptr && !isTerminated(loopBlock)) {
			builder->CreateBr(loopBodyBB); // Loop forever
		}

		loopStack.pop_back();

		// Continue after loop (only reached via break)
		builder->SetInsertPoint(loopExitBB);
	}

	// `while` / `until` inside a loop body: pop the flag and, when it says so, leave the innermost
	// loop the way `break` does -- defers first, then the exit edge, recorded for the merge at the
	// loop exit. Otherwise control falls through to the rest of the body.
	void LlvmGenerator::Impl::generateConditionalBreak(AstNodeConditionalBreak* node, llvm::Value* ctx) {
		llvm::Function* currentFn = builder->GetInsertBlock()->getParent();
		const std::string keyword = node->keyword();
		llvm::BasicBlock* exitBB = llvm::BasicBlock::Create(*context, keyword + ".exit", currentFn);
		llvm::BasicBlock* contBB = llvm::BasicBlock::Create(*context, keyword + ".cont", currentFn);

		llvm::Value* flag = nullptr;
		if (useCompileTimeStack) {
			flag = builder->getInt64(0);
			if (!compileTimeStack.empty()) {
				flag = compileTimeStack.back();
				compileTimeStack.pop_back();
			}
		} else {
			// Inline pop of the flag, matching the shape `if` uses
			llvm::BasicBlock* underflowBB = llvm::BasicBlock::Create(*context, keyword + ".underflow", currentFn);
			llvm::BasicBlock* popBB = llvm::BasicBlock::Create(*context, keyword + ".pop", currentFn);

			llvm::Value* stPtr = builder->CreateStructGEP(contextStructTy, ctx, 0, "st_ptr");
			llvm::Value* st = builder->CreateLoad(ptrTy, stPtr, "st");
			llvm::Value* sizePtr = builder->CreateStructGEP(stackStructTy, st, 2, "size_ptr");
			llvm::Value* size = builder->CreateLoad(int64Ty, sizePtr, "size");
			llvm::Value* isEmpty = builder->CreateICmpEQ(size, builder->getInt64(0), "is_empty");
			builder->CreateCondBr(isEmpty, underflowBB, popBB);

			builder->SetInsertPoint(underflowBB);
			emitFatalError(ctx,
					("Fatal error in " + keyword + ": Stack underflow (requires 1 value for condition)\n").c_str());

			builder->SetInsertPoint(popBB);
			llvm::Value* dataPtr = builder->CreateStructGEP(stackStructTy, st, 0, "data_ptr");
			llvm::Value* data = builder->CreateLoad(ptrTy, dataPtr, "data");
			llvm::Value* topIdx = builder->CreateSub(size, builder->getInt64(1), "top_idx");
			llvm::Value* topElemPtr = builder->CreateGEP(stackElementTy, data, topIdx, "top_elem");
			llvm::Value* valuePtr = builder->CreateStructGEP(stackElementTy, topElemPtr, 0, "value_ptr");
			flag = builder->CreateLoad(int64Ty, valuePtr, "value64");
			llvm::Value* newSize = builder->CreateSub(size, builder->getInt64(1), "new_size");
			builder->CreateStore(newSize, sizePtr);
		}

		auto leaves = node->breakWhen() ? builder->CreateICmpNE(flag, builder->getInt64(0), keyword + ".test")
										: builder->CreateICmpEQ(flag, builder->getInt64(0), keyword + ".test");
		builder->CreateCondBr(leaves, exitBB, contBB);

		builder->SetInsertPoint(exitBB);
		if (!loopStack.empty()) {
			emitDeferScope(ctx);
			if (useCompileTimeStack) {
				loopStack.back().breaks.emplace_back(builder->GetInsertBlock(), compileTimeStack);
			}
			builder->CreateBr(loopStack.back().breakTarget);
		} else {
			builder->CreateBr(contBB);
		}

		builder->SetInsertPoint(contBB);
	}

	void LlvmGenerator::Impl::generateNode(IAstNode* node, llvm::Value* ctx) {
		if (!node) {
			return;
		}

		// Set debug location for this node
		if (debugInfoEnabled && debugBuilder && !debugScopeStack.empty()) {
			unsigned line = static_cast<unsigned>(node->line());
			unsigned column = static_cast<unsigned>(node->column());
			if (line > 0) {
				auto debugLoc = llvm::DILocation::get(*context, line, column, debugScopeStack.back());
				builder->SetCurrentDebugLocation(debugLoc);
			}
		}

		auto nodeType = node->type();

		switch (nodeType) {
		case IAstNode::Type::LITERAL:
			generateLiteral(static_cast<AstNodeLiteral*>(node), ctx);
			break;
		case IAstNode::Type::INSTRUCTION:
			generateInstruction(static_cast<AstNodeInstruction*>(node), ctx);
			break;
		case IAstNode::Type::LOCAL:
			generateLocal(static_cast<AstNodeLocal*>(node), ctx);
			break;
		case IAstNode::Type::IF_STATEMENT:
			generateIf(static_cast<AstNodeIfStatement*>(node), ctx);
			break;
		case IAstNode::Type::FOR_STATEMENT:
			generateFor(static_cast<AstNodeForStatement*>(node), ctx);
			break;
		case IAstNode::Type::LOOP_STATEMENT:
			generateLoop(static_cast<AstNodeLoopStatement*>(node), ctx);
			break;
		case IAstNode::Type::CONDITIONAL_BREAK:
			generateConditionalBreak(static_cast<AstNodeConditionalBreak*>(node), ctx);
			break;
		case IAstNode::Type::SWITCH_STATEMENT:
			generateSwitchStatement(static_cast<AstNodeSwitchStatement*>(node), ctx);
			break;
		case IAstNode::Type::BREAK_STATEMENT:
			// Execute defer scope before breaking from current loop
			if (!loopStack.empty()) {
				// Generate IR to execute defers before breaking
				emitDeferScope(ctx);
				// Record break state for compile-time stack merging at loop exit
				if (useCompileTimeStack) {
					loopStack.back().breaks.emplace_back(builder->GetInsertBlock(), compileTimeStack);
				}
				builder->CreateBr(loopStack.back().breakTarget);
			}
			break;
		case IAstNode::Type::CONTINUE_STATEMENT:
			// Execute defer scope before continuing to next iteration
			if (!loopStack.empty()) {
				// Generate IR to execute defers before continuing
				emitDeferScope(ctx);
				// Record continue state for compile-time stack merging
				if (useCompileTimeStack) {
					loopStack.back().continues.emplace_back(builder->GetInsertBlock(), compileTimeStack);
				}
				builder->CreateBr(loopStack.back().continueTarget);
			}
			break;
		case IAstNode::Type::RETURN_STATEMENT:
			// Return from current function — defers are executed in the return block itself, and
			// in a loop on the way there (enterDeferScope)
			if (currentFunctionReturnBlock) {
				// For native functions, store return value before branching
				if (useCompileTimeStack && currentNativeInfo) {
					storeNativeResults(*currentNativeInfo);
				}
				builder->CreateBr(currentFunctionReturnBlock);
			}
			break;
		case IAstNode::Type::DEFER_STATEMENT:
			// Collect the defer for execution at scope end, and arm it here so that a path which
			// never reaches this statement does not run the body.
			registerDefer(static_cast<AstNodeDefer*>(node), ctx);
			break;
		case IAstNode::Type::IDENTIFIER:
			generateIdentifier(static_cast<AstNodeIdentifier*>(node), ctx);
			break;
		case IAstNode::Type::FUNCTION_POINTER_REFERENCE:
			generateFunctionPointer(static_cast<AstNodeFunctionPointerReference*>(node), ctx);
			break;
		case IAstNode::Type::ANONYMOUS_FUNCTION:
			generateAnonymousFunction(static_cast<AstNodeAnonymousFunction*>(node), ctx);
			break;
		case IAstNode::Type::BLOCK:
			// For blocks, just recursively generate all children
			for (auto* child : node->children()) {
				generateNode(child, ctx);
				// Stop if we've added a terminator (return, break, continue)
				llvm::BasicBlock* currentBlock = builder->GetInsertBlock();
				if (isTerminated(currentBlock)) {
					break;
				}
			}
			break;
		case IAstNode::Type::FUNCTION_DECLARATION:
			// Skip - functions are handled at the top level
			break;
		case IAstNode::Type::TEST_DECLARATION:
			// Skip - tests are handled at the top level
			break;
		case IAstNode::Type::SCOPED_IDENTIFIER:
			generateScopedIdentifier(static_cast<AstNodeScopedIdentifier*>(node), ctx);
			break;
		case IAstNode::Type::USE_STATEMENT:
			// Use statements are handled during program generation, not during execution
			break;
		case IAstNode::Type::FIELD_ACCESS:
			generateFieldAccess(static_cast<AstNodeFieldAccess*>(node), ctx);
			break;
		case IAstNode::Type::FIELD_SET:
			generateFieldSet(static_cast<AstNodeFieldSet*>(node), ctx);
			break;
		case IAstNode::Type::STRUCT_DECLARATION:
			// Struct declarations are processed during program generation, not during execution
			break;
		case IAstNode::Type::STRUCT_CONSTRUCTION: {
			// Struct construction with named fields: StructName { field1: expr1 field2: expr2 }
			AstNodeStructConstruction* construct = static_cast<AstNodeStructConstruction*>(node);
			const std::string& structName = construct->structName();
			const auto& fieldInits = construct->fieldInits();

			// Get struct layout to know field order (use helper to handle qualified names)
			const StructLayout* layoutPtr = findStructDefinition(structName);
			if (layoutPtr == nullptr) {
				std::cerr << "quadc: error: internal: Unknown struct type in construction: " << structName << std::endl;
				compilationFailed = true;
				break;
			}

			const StructLayout& layout = *layoutPtr;

			// Build a map from field name to initializer
			std::unordered_map<std::string, const StructFieldInit*> initMap;
			for (const auto& init : fieldInits) {
				initMap[init.fieldName] = &init;
			}

			// Generate code for field initializers in struct definition order
			// (generateStructConstruction pops them in reverse order)
			for (const auto& field : layout.fields) {
				auto initIt = initMap.find(field.name);
				if (initIt != initMap.end()) {
					// Generate code for the field initializer expression
					for (const auto& valueNodePtr : initIt->second->valueNodes) {
						IAstNode* valueNode = valueNodePtr.get();
						generateNode(valueNode, ctx);
					}
					// Into the field's own representation: an i64 stored as an f64 field's
					// bits read back as a denormal
					if (initIt->second->cast != CastDirection::NONE) {
						generateCastInstructions({initIt->second->cast}, structName + "." + field.name, false, ctx);
					}
				} else if (!field.defaultValue.empty()) {
					// Use default value for this field
					generateFieldDefault(layout, field, ctx);
					if (const CastDirection cast = construct->defaultCast(field.name); cast != CastDirection::NONE) {
						generateCastInstructions({cast}, structName + "." + field.name, false, ctx);
					}
				} else {
					// Missing field with no default - should have been caught by semantic validator
					std::cerr << "quadc: error: internal: Missing field initializer for '" << field.name
							  << "' in struct " << structName << std::endl;
					compilationFailed = true;
				}
			}

			// Now construct the struct (pops values from stack)
			// Use the layout name (which is qualified for module structs)
			generateStructConstruction(layout.name, ctx);
			break;
		}
		case IAstNode::Type::ARRAY_LITERAL:
			generateArrayLiteral(static_cast<AstNodeArrayLiteral*>(node), ctx);
			break;
		default:
			// Ignore other node types for now
			break;
		}
	}

} // namespace Qd
