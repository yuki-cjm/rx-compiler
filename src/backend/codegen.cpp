#include "codegen.hpp"

#include <algorithm>
#include <cassert>
#include <stdexcept>
#include <vector>

namespace rx::backend {

namespace {

bool isPowerOfTwo(std::uint32_t value) {
    return value != 0 && (value & (value - 1)) == 0;
}

unsigned log2Uint32(std::uint32_t value) {
    unsigned shift = 0;
    while (value > 1) {
        value >>= 1;
        ++shift;
    }
    return shift;
}

const char *binaryOpMnemonic(ir::Opcode opcode) {
    switch (opcode) {
        case ir::Opcode::Add:
            return "add";
        case ir::Opcode::Sub:
            return "sub";
        case ir::Opcode::Mul:
            return "mul";
        case ir::Opcode::SDiv:
            return "div";
        case ir::Opcode::UDiv:
            return "divu";
        case ir::Opcode::SRem:
            return "rem";
        case ir::Opcode::URem:
            return "remu";
        case ir::Opcode::Shl:
            return "sll";
        case ir::Opcode::LShr:
            return "srl";
        case ir::Opcode::AShr:
            return "sra";
        case ir::Opcode::And:
            return "and";
        case ir::Opcode::Or:
            return "or";
        case ir::Opcode::Xor:
            return "xor";
        default:
            return nullptr;
    }
}

bool isSignedBinaryOp(ir::Opcode opcode) {
    return opcode == ir::Opcode::SDiv || opcode == ir::Opcode::SRem ||
           opcode == ir::Opcode::AShr;
}

bool isSignedPred(ir::ICmpPred pred) {
    return pred == ir::ICmpPred::SLT || pred == ir::ICmpPred::SLE ||
           pred == ir::ICmpPred::SGT || pred == ir::ICmpPred::SGE;
}

} // namespace

unsigned RV32Codegen::alignToPowerOfTwo(std::uint32_t align) {
    if (align <= 1) {
        return 0;
    }
    unsigned p = 0;
    std::uint32_t v = 1;
    while (v < align) {
        v <<= 1;
        ++p;
    }
    return p;
}

std::uint32_t RV32Codegen::maskToBitWidth(std::uint64_t value,
                                          unsigned bitWidth) {
    if (bitWidth == 0 || bitWidth >= 32) {
        return static_cast<std::uint32_t>(value & 0xFFFFFFFFULL);
    }
    std::uint64_t mask = (std::uint64_t{1} << bitWidth) - 1;
    return static_cast<std::uint32_t>(value & mask);
}

void RV32Codegen::emitModule(const ir::Module &module, std::ostream &out) {
    AsmEmitter emitter(out);

    bool emittedGlobals = emitGlobals(module, emitter);

    bool emittedTextHeader = false;
    unsigned fnIndex = 0;
    for (const auto &fn : module.functions) {
        if (fn->isDeclaration || fn->blocks.empty()) {
            continue;
        }
        if (!emittedTextHeader) {
            if (emittedGlobals) {
                emitter.emitBlankLine();
            }
            emitter.emitTextSection();
            emittedTextHeader = true;
        } else {
            emitter.emitBlankLine();
        }
        emitFunction(*fn, fnIndex++, emitter);
    }
}

bool RV32Codegen::emitGlobals(const ir::Module &module, AsmEmitter &emitter) {
    std::vector<const ir::GlobalVariable *> rodataGlobals;
    std::vector<const ir::GlobalVariable *> dataGlobals;

    for (const auto &global : module.globals) {
        if (!global->initializer) {
            continue;
        }
        if (global->isConstant) {
            rodataGlobals.push_back(global.get());
        } else {
            dataGlobals.push_back(global.get());
        }
    }

    if (!rodataGlobals.empty()) {
        emitter.emitRodataSection();
        for (const ir::GlobalVariable *g : rodataGlobals) {
            unsigned p2 = alignToPowerOfTwo(layout_.alignOf(g->type));
            if (p2 > 0) {
                emitter.emitAlign(p2);
            }
            emitter.emitLabel(g->name);
            emitConstantData(*g->initializer, emitter);
        }
    }

    if (!dataGlobals.empty()) {
        if (!rodataGlobals.empty()) {
            emitter.emitBlankLine();
        }
        emitter.emitDataSection();
        for (const ir::GlobalVariable *g : dataGlobals) {
            unsigned p2 = alignToPowerOfTwo(layout_.alignOf(g->type));
            if (p2 > 0) {
                emitter.emitAlign(p2);
            }
            emitter.emitLabel(g->name);
            emitConstantData(*g->initializer, emitter);
        }
    }

    return !rodataGlobals.empty() || !dataGlobals.empty();
}

void RV32Codegen::emitConstantData(const ir::Constant &constant,
                                   AsmEmitter &emitter) {
    switch (constant.constantKind) {
        case ir::ConstantKind::String: {
            std::vector<std::uint8_t> bytes;
            bytes.reserve(constant.stringValue.size() + 1);
            for (unsigned char ch : constant.stringValue) {
                bytes.push_back(ch);
            }
            bytes.push_back(0);
            emitter.emitBytes(bytes);
            return;
        }
        case ir::ConstantKind::Int: {
            std::uint32_t masked =
                maskToBitWidth(constant.intValue, constant.bitWidth);
            if (constant.bitWidth <= 8) {
                emitter.emitBytes({static_cast<std::uint8_t>(masked & 0xFFU)});
            } else if (constant.bitWidth <= 16) {
                emitter.emitHalf(static_cast<std::uint16_t>(masked & 0xFFFFU));
            } else {
                emitter.emitWord(masked);
            }
            return;
        }
        case ir::ConstantKind::Null:
            emitter.emitWord(0);
            return;
        case ir::ConstantKind::Undef:
            emitter.emitZero(layout_.sizeOf(constant.type));
            return;
        case ir::ConstantKind::Array:
            for (const ir::ConstantPtr &elem : constant.elements) {
                if (elem) {
                    emitConstantData(*elem, emitter);
                }
            }
            return;
        case ir::ConstantKind::Struct: {
            std::uint32_t offset = 0;
            for (std::size_t i = 0; i < constant.elements.size(); ++i) {
                const ir::ConstantPtr &field = constant.elements[i];
                if (!field) {
                    continue;
                }
                TypeLayout fl = layout_.layoutOf(field->type);
                std::uint32_t aligned = IRLayout::alignUp(offset, fl.align);
                if (aligned > offset) {
                    emitter.emitZero(aligned - offset);
                }
                emitConstantData(*field, emitter);
                offset = aligned + fl.size;
            }
            std::uint32_t totalSize = layout_.sizeOf(constant.type);
            if (totalSize > offset) {
                emitter.emitZero(totalSize - offset);
            }
            return;
        }
    }
}

void RV32Codegen::emitFunction(const ir::Function &function, unsigned fnIndex,
                               AsmEmitter &emitter) {
    currentFnIndex_ = fnIndex;
    skipLabelCounter_ = 0;
    currentBlock_ = nullptr;
    phiPlan_ = PhiPlan(function, fnIndex);
    frame_ = StackFrame(function, layout_, phiPlan_.maxEdgeCopies());
    blockLabels_.clear();
    epilogueLabel_ = ".L_epilogue_" + std::to_string(fnIndex);

    for (std::size_t i = 0; i < function.blocks.size(); ++i) {
        blockLabels_[function.blocks[i].get()] =
            ".L_bb_" + std::to_string(fnIndex) + "_" + std::to_string(i);
    }

    emitter.emitAlign(2);
    if (function.name == "main") {
        emitter.emitGlobl(function.name);
    }
    emitter.emitLabel(function.name);

    emitPrologue(function, emitter);

    for (const auto &block : function.blocks) {
        emitBasicBlock(*block, emitter);
    }

    emitPhiTrampolines(emitter);
    emitEpilogue(emitter);
}

void RV32Codegen::emitPrologue(const ir::Function &function,
                               AsmEmitter &emitter) {
    const std::int32_t frameSize = static_cast<std::int32_t>(frame_.frameSize());

    emitter.emitAddi("sp", "sp", -frameSize);
    emitter.emitStore("ra", "sp", frameSize + frame_.raOffset(), 4);
    emitter.emitStore("s0", "sp", frameSize + frame_.s0Offset(), 4);
    emitter.emitAddi("s0", "sp", frameSize);

    const std::size_t regArgCount =
        std::min<std::size_t>(function.arguments.size(), 8);
    for (std::size_t i = 0; i < regArgCount; ++i) {
        emitter.emitStore("a" + std::to_string(i), "s0",
                          frame_.valueOffset(function.arguments[i].get()), 4);
    }
}

void RV32Codegen::emitEpilogue(AsmEmitter &emitter) {
    emitter.emitLabel(epilogueLabel_);
    emitter.emitLoad("ra", "s0", frame_.raOffset(), 4);
    emitter.emitMv("t0", "s0");
    emitter.emitLoad("s0", "s0", frame_.s0Offset(), 4);
    emitter.emitMv("sp", "t0");
    emitter.emitRet();
}

void RV32Codegen::emitBasicBlock(const ir::BasicBlock &block,
                                 AsmEmitter &emitter) {
    currentBlock_ = &block;
    emitter.emitLabel(blockLabels_.at(&block));
    for (const auto &inst : block.instructions) {
        emitInstruction(*inst, emitter);
    }
}

void RV32Codegen::emitInstruction(const ir::Instruction &inst,
                                  AsmEmitter &emitter) {
    switch (inst.opcode) {
        case ir::Opcode::Alloca:
            return;
        case ir::Opcode::Load:
            emitLoadInst(inst, emitter);
            return;
        case ir::Opcode::Store:
            emitStoreInst(inst, emitter);
            return;
        case ir::Opcode::Add:
        case ir::Opcode::Sub:
        case ir::Opcode::Mul:
        case ir::Opcode::SDiv:
        case ir::Opcode::UDiv:
        case ir::Opcode::SRem:
        case ir::Opcode::URem:
        case ir::Opcode::Shl:
        case ir::Opcode::LShr:
        case ir::Opcode::AShr:
        case ir::Opcode::And:
        case ir::Opcode::Or:
        case ir::Opcode::Xor:
            emitBinaryInst(inst, emitter);
            return;
        case ir::Opcode::ICmp:
            emitICmpInst(inst, emitter);
            return;
        case ir::Opcode::ZExt:
        case ir::Opcode::SExt:
        case ir::Opcode::Trunc:
        case ir::Opcode::BitCast:
        case ir::Opcode::PtrToInt:
        case ir::Opcode::IntToPtr:
            emitCastInst(inst, emitter);
            return;
        case ir::Opcode::GetElementPtr:
            emitGepInst(inst, emitter);
            return;
        case ir::Opcode::Br:
            if (!inst.trueTarget) {
                throw std::runtime_error("Br instruction missing target block");
            }
            if (const auto *copies =
                    phiPlan_.edgeCopies(currentBlock_, inst.trueTarget)) {
                emitPhiCopies(*copies, emitter);
            }
            emitter.emitJump(blockLabels_.at(inst.trueTarget));
            return;
        case ir::Opcode::CondBr: {
            if (!inst.trueTarget || !inst.falseTarget) {
                throw std::runtime_error(
                    "CondBr instruction missing target block");
            }
            loadValue(inst.operands[0], "t0", emitter);
            const std::string *trueTramp =
                phiPlan_.trampolineLabel(currentBlock_, inst.trueTarget);
            const std::string *falseTramp =
                phiPlan_.trampolineLabel(currentBlock_, inst.falseTarget);
            const std::string &trueLabel =
                trueTramp ? *trueTramp : blockLabels_.at(inst.trueTarget);
            const std::string &falseLabel =
                falseTramp ? *falseTramp : blockLabels_.at(inst.falseTarget);
            emitter.emitLongCondBranch("t0", trueLabel, falseLabel,
                                       nextSkipLabel());
            return;
        }
        case ir::Opcode::Ret:
            if (!inst.operands.empty()) {
                loadValue(inst.operands[0], "a0", emitter);
            }
            emitter.emitJump(epilogueLabel_);
            return;
        case ir::Opcode::Unreachable:
            emitter.emitComment("unreachable");
            return;
        case ir::Opcode::Call:
            emitCallInst(inst, emitter);
            return;
        case ir::Opcode::Phi:
            return;
    }
}

void RV32Codegen::emitPhiCopies(const std::vector<PhiCopy> &copies,
                                AsmEmitter &emitter) {
    if (copies.empty()) {
        return;
    }
    if (copies.size() == 1) {
        if (frame_.hasValueSlot(copies[0].phi)) {
            loadValue(copies[0].incoming, "t0", emitter);
            storeResult(copies[0].phi, "t0", emitter);
        }
        return;
    }
    // Two-phase copy via temp slots to preserve parallel phi semantics.
    for (std::size_t i = 0; i < copies.size(); ++i) {
        if (!frame_.hasValueSlot(copies[i].phi)) {
            continue;
        }
        loadValue(copies[i].incoming, "t0", emitter);
        emitter.emitStore("t0", "s0", frame_.phiTempOffset(i), 4);
    }
    for (std::size_t i = 0; i < copies.size(); ++i) {
        if (!frame_.hasValueSlot(copies[i].phi)) {
            continue;
        }
        emitter.emitLoad("t0", "s0", frame_.phiTempOffset(i), 4);
        storeResult(copies[i].phi, "t0", emitter);
    }
}

void RV32Codegen::emitPhiTrampolines(AsmEmitter &emitter) {
    for (const PhiTrampoline &tramp : phiPlan_.trampolines()) {
        emitter.emitLabel(tramp.label);
        emitPhiCopies(tramp.copies, emitter);
        emitter.emitJump(blockLabels_.at(tramp.target));
    }
}

void RV32Codegen::emitLoadInst(const ir::Instruction &inst,
                               AsmEmitter &emitter) {
    std::uint32_t bytes = layout_.sizeOf(inst.type);
    if (bytes == 0) {
        return;
    }
    loadValue(inst.operands[0], "t0", emitter);
    emitter.emitLoad("t1", "t0", 0, bytes, false);
    if (inst.type && inst.type->isInt() && inst.type->bitWidth == 1) {
        emitter.emitIType("andi", "t1", "t1", 1);
    }
    storeResult(&inst, "t1", emitter);
}

void RV32Codegen::emitStoreInst(const ir::Instruction &inst,
                                AsmEmitter &emitter) {
    std::uint32_t bytes = layout_.sizeOf(inst.operands[0]->type);
    if (bytes == 0) {
        return;
    }
    loadValue(inst.operands[0], "t0", emitter);
    loadValue(inst.operands[1], "t1", emitter);
    emitter.emitStore("t0", "t1", 0, bytes);
}

void RV32Codegen::emitBinaryInst(const ir::Instruction &inst,
                                 AsmEmitter &emitter) {
    loadValue(inst.operands[0], "t0", emitter);
    loadValue(inst.operands[1], "t1", emitter);

    unsigned bitWidth =
        (inst.type && inst.type->isInt()) ? inst.type->bitWidth : 32;
    if (bitWidth < 32 && isSignedBinaryOp(inst.opcode)) {
        signExtendReg("t0", bitWidth, emitter);
        if (inst.opcode != ir::Opcode::AShr) {
            signExtendReg("t1", bitWidth, emitter);
        }
    }

    const char *mnemonic = binaryOpMnemonic(inst.opcode);
    assert(mnemonic != nullptr);
    emitter.emitRType(mnemonic, "t2", "t0", "t1");

    if (bitWidth < 32) {
        maskRegToWidth("t2", bitWidth, emitter);
    }
    storeResult(&inst, "t2", emitter);
}

void RV32Codegen::emitICmpInst(const ir::Instruction &inst,
                               AsmEmitter &emitter) {
    loadValue(inst.operands[0], "t0", emitter);
    loadValue(inst.operands[1], "t1", emitter);

    const ir::TypePtr &opTy = inst.operands[0]->type;
    if (opTy && opTy->isInt() && opTy->bitWidth < 32 &&
        isSignedPred(inst.icmpPred)) {
        signExtendReg("t0", opTy->bitWidth, emitter);
        signExtendReg("t1", opTy->bitWidth, emitter);
    }

    switch (inst.icmpPred) {
        case ir::ICmpPred::EQ:
            emitter.emitRType("sub", "t2", "t0", "t1");
            emitter.emitUnaryPseudo("seqz", "t2", "t2");
            break;
        case ir::ICmpPred::NE:
            emitter.emitRType("sub", "t2", "t0", "t1");
            emitter.emitUnaryPseudo("snez", "t2", "t2");
            break;
        case ir::ICmpPred::SLT:
            emitter.emitRType("slt", "t2", "t0", "t1");
            break;
        case ir::ICmpPred::SLE:
            emitter.emitRType("slt", "t2", "t1", "t0");
            emitter.emitIType("xori", "t2", "t2", 1);
            break;
        case ir::ICmpPred::SGT:
            emitter.emitRType("slt", "t2", "t1", "t0");
            break;
        case ir::ICmpPred::SGE:
            emitter.emitRType("slt", "t2", "t0", "t1");
            emitter.emitIType("xori", "t2", "t2", 1);
            break;
        case ir::ICmpPred::ULT:
            emitter.emitRType("sltu", "t2", "t0", "t1");
            break;
        case ir::ICmpPred::ULE:
            emitter.emitRType("sltu", "t2", "t1", "t0");
            emitter.emitIType("xori", "t2", "t2", 1);
            break;
        case ir::ICmpPred::UGT:
            emitter.emitRType("sltu", "t2", "t1", "t0");
            break;
        case ir::ICmpPred::UGE:
            emitter.emitRType("sltu", "t2", "t0", "t1");
            emitter.emitIType("xori", "t2", "t2", 1);
            break;
    }

    storeResult(&inst, "t2", emitter);
}

void RV32Codegen::emitCastInst(const ir::Instruction &inst,
                               AsmEmitter &emitter) {
    loadValue(inst.operands[0], "t0", emitter);

    const ir::TypePtr &srcTy = inst.operands[0]->type;
    const ir::TypePtr &dstTy = inst.type;
    unsigned srcBits = (srcTy && srcTy->isInt()) ? srcTy->bitWidth : 32;
    unsigned dstBits = (dstTy && dstTy->isInt()) ? dstTy->bitWidth : 32;

    switch (inst.opcode) {
        case ir::Opcode::Trunc:
            maskRegToWidth("t0", dstBits, emitter);
            break;
        case ir::Opcode::ZExt:
            maskRegToWidth("t0", srcBits, emitter);
            break;
        case ir::Opcode::SExt:
            signExtendReg("t0", srcBits, emitter);
            if (dstBits < 32) {
                maskRegToWidth("t0", dstBits, emitter);
            }
            break;
        case ir::Opcode::BitCast:
        case ir::Opcode::PtrToInt:
        case ir::Opcode::IntToPtr:
            break;
        default:
            break;
    }

    storeResult(&inst, "t0", emitter);
}

void RV32Codegen::emitGepInst(const ir::Instruction &inst,
                              AsmEmitter &emitter) {
    loadValue(inst.operands[0], "t0", emitter);
    ir::TypePtr curType = inst.sourceType;

    auto addScaledIndex = [&](const ir::Value *idxVal, std::uint32_t stride) {
        if (stride == 0) {
            return;
        }
        if (auto *c = dynamic_cast<const ir::Constant *>(idxVal)) {
            if (c->constantKind == ir::ConstantKind::Int) {
                std::int64_t signedIdx = static_cast<std::int32_t>(
                    maskToBitWidth(c->intValue, c->bitWidth));
                std::int32_t byteOff = static_cast<std::int32_t>(
                    signedIdx * static_cast<std::int64_t>(stride));
                emitter.emitAddi("t0", "t0", byteOff);
                return;
            }
        }
        loadValue(idxVal, "t1", emitter);
        if (stride == 1) {
            emitter.emitRType("add", "t0", "t0", "t1");
        } else if (isPowerOfTwo(stride)) {
            emitter.emitIType("slli", "t1", "t1",
                              static_cast<std::int32_t>(log2Uint32(stride)));
            emitter.emitRType("add", "t0", "t0", "t1");
        } else {
            emitter.emitLi("t2", static_cast<std::int32_t>(stride));
            emitter.emitRType("mul", "t1", "t1", "t2");
            emitter.emitRType("add", "t0", "t0", "t1");
        }
    };

    for (std::size_t i = 1; i < inst.operands.size(); ++i) {
        const ir::Value *idxVal = inst.operands[i];
        if (i == 1) {
            addScaledIndex(idxVal, layout_.sizeOf(curType));
        } else if (curType && curType->isArray()) {
            curType = curType->element;
            addScaledIndex(idxVal, layout_.sizeOf(curType));
        } else if (curType && curType->isStruct()) {
            auto *c = dynamic_cast<const ir::Constant *>(idxVal);
            if (!c || c->constantKind != ir::ConstantKind::Int) {
                throw std::runtime_error(
                    "non-constant struct field index in GetElementPtr");
            }
            std::size_t fieldIdx = static_cast<std::size_t>(c->intValue);
            std::uint32_t fieldOff = layout_.fieldOffset(curType, fieldIdx);
            emitter.emitAddi("t0", "t0", static_cast<std::int32_t>(fieldOff));
            curType = curType->fields[fieldIdx];
        } else {
            throw std::runtime_error("invalid nested type in GetElementPtr");
        }
    }

    storeResult(&inst, "t0", emitter);
}

void RV32Codegen::emitCallInst(const ir::Instruction &inst,
                               AsmEmitter &emitter) {
    if (!inst.callee) {
        throw std::runtime_error("Call instruction missing callee");
    }
    for (std::size_t i = 8; i < inst.operands.size(); ++i) {
        loadValue(inst.operands[i], "t0", emitter);
        std::int32_t stackOff = static_cast<std::int32_t>((i - 8) * 4);
        emitter.emitStore("t0", "sp", stackOff, 4);
    }

    const std::size_t regArgCount =
        std::min<std::size_t>(inst.operands.size(), 8);
    for (std::size_t i = 0; i < regArgCount; ++i) {
        loadValue(inst.operands[i], "a" + std::to_string(i), emitter);
    }

    emitter.emitCall(inst.callee->name);

    if (inst.type && !inst.type->isVoid()) {
        storeResult(&inst, "a0", emitter);
    }
}

void RV32Codegen::loadValue(const ir::Value *value, const std::string &dstReg,
                            AsmEmitter &emitter) {
    assert(value != nullptr);

    if (auto *c = dynamic_cast<const ir::Constant *>(value)) {
        switch (c->constantKind) {
            case ir::ConstantKind::Int: {
                std::uint32_t masked = maskToBitWidth(c->intValue, c->bitWidth);
                emitter.emitLi(dstReg, static_cast<std::int32_t>(masked));
                return;
            }
            case ir::ConstantKind::Null:
            case ir::ConstantKind::Undef:
                emitter.emitLi(dstReg, 0);
                return;
            case ir::ConstantKind::String:
                if (!c->stringGlobal) {
                    throw std::runtime_error(
                        "string constant missing backing GlobalVariable");
                }
                emitter.emitLa(dstReg, c->stringGlobal->name);
                return;
            case ir::ConstantKind::Array:
            case ir::ConstantKind::Struct:
                throw std::runtime_error(
                    "aggregate constant cannot be loaded directly into scalar register");
        }
    }

    if (auto *g = dynamic_cast<const ir::GlobalVariable *>(value)) {
        emitter.emitLa(dstReg, g->name);
        return;
    }

    if (auto *fn = dynamic_cast<const ir::Function *>(value)) {
        emitter.emitLa(dstReg, fn->name);
        return;
    }

    if (frame_.hasAllocaSlot(value)) {
        emitter.emitAddi(dstReg, "s0", frame_.allocaOffset(value));
        return;
    }

    emitter.emitLoad(dstReg, "s0", frame_.valueOffset(value), 4);
}

void RV32Codegen::storeResult(const ir::Instruction *inst,
                              const std::string &srcReg, AsmEmitter &emitter) {
    emitter.emitStore(srcReg, "s0", frame_.valueOffset(inst), 4);
}

void RV32Codegen::maskRegToWidth(const std::string &reg, unsigned bitWidth,
                                 AsmEmitter &emitter) {
    if (bitWidth == 1) {
        emitter.emitIType("andi", reg, reg, 1);
    } else if (bitWidth == 8) {
        emitter.emitIType("andi", reg, reg, 255);
    } else if (bitWidth < 32) {
        std::int32_t shift = static_cast<std::int32_t>(32 - bitWidth);
        emitter.emitIType("slli", reg, reg, shift);
        emitter.emitIType("srli", reg, reg, shift);
    }
}

void RV32Codegen::signExtendReg(const std::string &reg, unsigned srcBitWidth,
                                AsmEmitter &emitter) {
    if (srcBitWidth > 0 && srcBitWidth < 32) {
        std::int32_t shift = static_cast<std::int32_t>(32 - srcBitWidth);
        emitter.emitIType("slli", reg, reg, shift);
        emitter.emitIType("srai", reg, reg, shift);
    }
}

std::string RV32Codegen::nextSkipLabel() {
    return ".L_brskip_" + std::to_string(currentFnIndex_) + "_" +
           std::to_string(skipLabelCounter_++);
}

} // namespace rx::backend
