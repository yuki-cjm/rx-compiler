#include "ir_value.hpp"

#include "ir_printer.hpp"

#include <utility>

namespace rx::ir {

namespace {

bool isTerminatorOpcode(Opcode opcode) {
    switch (opcode) {
        case Opcode::Br:
        case Opcode::CondBr:
        case Opcode::Ret:
        case Opcode::Unreachable:
            return true;
        default:
            return false;
    }
}

} // namespace

bool BasicBlock::hasTerminator() const {
    if (instructions.empty()) {
        return false;
    }
    return isTerminatorOpcode(instructions.back()->opcode);
}

Instruction *BasicBlock::append(std::unique_ptr<Instruction> inst) {
    Instruction *raw = inst.get();
    instructions.push_back(std::move(inst));
    return raw;
}

Instruction *BasicBlock::prependAlloca(std::unique_ptr<Instruction> inst) {
    auto pos = instructions.begin();
    while (pos != instructions.end() && (*pos)->opcode == Opcode::Alloca) {
        ++pos;
    }
    Instruction *raw = inst.get();
    instructions.insert(pos, std::move(inst));
    return raw;
}

BasicBlock *Function::entryBlock() const {
    return blocks.empty() ? nullptr : blocks.front().get();
}

BasicBlock *Function::appendBlock(std::string blockName) {
    auto block = std::make_unique<BasicBlock>();
    block->parent = this;
    block->type = Type::makeVoid();
    if (!blockName.empty()) {
        block->name = std::move(blockName);
        block->hasName = true;
    }
    BasicBlock *raw = block.get();
    blocks.push_back(std::move(block));
    return raw;
}

Function *Module::getFunction(const std::string &fnName) const {
    for (const auto &fn : functions) {
        if (fn->name == fnName) {
            return fn.get();
        }
    }
    return nullptr;
}

GlobalVariable *Module::addGlobal(std::unique_ptr<GlobalVariable> global) {
    GlobalVariable *raw = global.get();
    globals.push_back(std::move(global));
    return raw;
}

Function *Module::addFunction(std::unique_ptr<Function> function) {
    Function *raw = function.get();
    functions.push_back(std::move(function));
    return raw;
}

ConstantPtr Module::ownConstant(ConstantPtr constant) {
    constants.push_back(constant);
    return constant;
}

void Module::print(std::ostream &out) const {
    IRPrinter printer(out);
    printer.printModule(*this);
}

} // namespace rx::ir
