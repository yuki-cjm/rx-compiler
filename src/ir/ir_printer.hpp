#pragma once

#include "ir_type.hpp"
#include "ir_value.hpp"

#include <iosfwd>
#include <string>
#include <unordered_map>

namespace rx::ir {

class IRPrinter {
  public:
    explicit IRPrinter(std::ostream &out);

    void printModule(const Module &module);

  private:
    void printType(const TypePtr &type);
    void printConstant(const Constant &constant);
    void printGlobal(const GlobalVariable &global);
    void printFunction(const Function &function);
    void printBasicBlock(const BasicBlock &block);
    void printInstruction(const Instruction &inst);
    std::string printValue(const Value &value);

    std::string formatType(const TypePtr &type) const;
    std::string formatConstant(const Constant &constant) const;
    std::string localNameOf(const Value &value) const;
    void assignUnnamedSlots(const Function &function);

    std::ostream &out_;
    std::unordered_map<const Value *, std::string> slotNames_;
};

} // namespace rx::ir
