#pragma once

#include "../ir/ir_value.hpp"
#include "asm_emitter.hpp"
#include "ir_layout.hpp"
#include "phi_elim.hpp"
#include "stack_frame.hpp"

#include <cstdint>
#include <iosfwd>
#include <string>
#include <unordered_map>

namespace rx::backend {

class RV32Codegen {
  public:
    void emitModule(const ir::Module &module, std::ostream &out);

  private:
    static unsigned alignToPowerOfTwo(std::uint32_t align);
    static std::uint32_t maskToBitWidth(std::uint64_t value, unsigned bitWidth);

    void emitGlobals(const ir::Module &module, AsmEmitter &emitter);
    void emitConstantData(const ir::Constant &constant, AsmEmitter &emitter);

    void emitFunction(const ir::Function &function, unsigned fnIndex,
                      AsmEmitter &emitter);
    void emitPrologue(const ir::Function &function, AsmEmitter &emitter);
    void emitEpilogue(AsmEmitter &emitter);

    void emitBasicBlock(const ir::BasicBlock &block, AsmEmitter &emitter);
    void emitInstruction(const ir::Instruction &inst, AsmEmitter &emitter);
    void emitPhiCopies(const std::vector<PhiCopy> &copies, AsmEmitter &emitter);
    void emitPhiTrampolines(AsmEmitter &emitter);

    void emitLoadInst(const ir::Instruction &inst, AsmEmitter &emitter);
    void emitStoreInst(const ir::Instruction &inst, AsmEmitter &emitter);
    void emitBinaryInst(const ir::Instruction &inst, AsmEmitter &emitter);
    void emitICmpInst(const ir::Instruction &inst, AsmEmitter &emitter);
    void emitCastInst(const ir::Instruction &inst, AsmEmitter &emitter);
    void emitGepInst(const ir::Instruction &inst, AsmEmitter &emitter);
    void emitCallInst(const ir::Instruction &inst, AsmEmitter &emitter);

    void loadValue(const ir::Value *value, const std::string &dstReg,
                   AsmEmitter &emitter);
    void storeResult(const ir::Instruction *inst, const std::string &srcReg,
                     AsmEmitter &emitter);
    void maskRegToWidth(const std::string &reg, unsigned bitWidth,
                        AsmEmitter &emitter);
    void signExtendReg(const std::string &reg, unsigned srcBitWidth,
                       AsmEmitter &emitter);
    std::string nextSkipLabel();

    IRLayout layout_;
    PhiPlan phiPlan_;
    StackFrame frame_;
    const ir::BasicBlock *currentBlock_ = nullptr;
    std::unordered_map<const ir::BasicBlock *, std::string> blockLabels_;
    std::string epilogueLabel_;
    unsigned currentFnIndex_ = 0;
    unsigned skipLabelCounter_ = 0;
};

} // namespace rx::backend
