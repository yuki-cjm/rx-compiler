#include "ir_printer.hpp"

#include <cstdio>
#include <functional>
#include <map>
#include <ostream>
#include <set>
#include <sstream>
#include <vector>

namespace rx::ir {

namespace {

std::string escapeLLVMString(const std::string &text) {
    std::string out;
    out.reserve(text.size() + 8);
    for (unsigned char ch : text) {
        if (ch >= 0x20 && ch <= 0x7E && ch != '"' && ch != '\\') {
            out.push_back(static_cast<char>(ch));
        } else {
            char buf[4];
            std::snprintf(buf, sizeof(buf), "\\%02X", static_cast<unsigned>(ch));
            out += buf;
        }
    }
    return out;
}

const char *icmpPredText(ICmpPred pred) {
    switch (pred) {
        case ICmpPred::EQ:
            return "eq";
        case ICmpPred::NE:
            return "ne";
        case ICmpPred::ULT:
            return "ult";
        case ICmpPred::ULE:
            return "ule";
        case ICmpPred::UGT:
            return "ugt";
        case ICmpPred::UGE:
            return "uge";
        case ICmpPred::SLT:
            return "slt";
        case ICmpPred::SLE:
            return "sle";
        case ICmpPred::SGT:
            return "sgt";
        case ICmpPred::SGE:
            return "sge";
    }
    return "eq";
}

const char *binaryOpcodeText(Opcode opcode) {
    switch (opcode) {
        case Opcode::Add:
            return "add";
        case Opcode::Sub:
            return "sub";
        case Opcode::Mul:
            return "mul";
        case Opcode::SDiv:
            return "sdiv";
        case Opcode::UDiv:
            return "udiv";
        case Opcode::SRem:
            return "srem";
        case Opcode::URem:
            return "urem";
        case Opcode::Shl:
            return "shl";
        case Opcode::LShr:
            return "lshr";
        case Opcode::AShr:
            return "ashr";
        case Opcode::And:
            return "and";
        case Opcode::Or:
            return "or";
        case Opcode::Xor:
            return "xor";
        default:
            return "";
    }
}

const char *castOpcodeText(Opcode opcode) {
    switch (opcode) {
        case Opcode::ZExt:
            return "zext";
        case Opcode::SExt:
            return "sext";
        case Opcode::Trunc:
            return "trunc";
        case Opcode::BitCast:
            return "bitcast";
        case Opcode::PtrToInt:
            return "ptrtoint";
        case Opcode::IntToPtr:
            return "inttoptr";
        default:
            return "";
    }
}

void collectTypesFromType(const TypePtr &type,
                          std::map<std::string, TypePtr> &structs,
                          std::set<const Type *> &visited) {
    if (!type || !visited.insert(type.get()).second) {
        return;
    }
    switch (type->kind) {
        case TypeKind::Void:
        case TypeKind::Int:
            break;
        case TypeKind::Ptr:
        case TypeKind::Array:
            collectTypesFromType(type->element, structs, visited);
            break;
        case TypeKind::Struct: {
            auto it = structs.find(type->name);
            if (it == structs.end() || (it->second->isOpaque && !type->isOpaque)) {
                structs[type->name] = type;
            }
            for (const TypePtr &field : type->fields) {
                collectTypesFromType(field, structs, visited);
            }
            break;
        }
        case TypeKind::Function:
            collectTypesFromType(type->result, structs, visited);
            for (const TypePtr &param : type->params) {
                collectTypesFromType(param, structs, visited);
            }
            break;
    }
}

void collectTypesFromConstant(const Constant &constant,
                              std::map<std::string, TypePtr> &structs,
                              std::set<const Type *> &visited) {
    collectTypesFromType(constant.type, structs, visited);
    for (const ConstantPtr &elem : constant.elements) {
        if (elem) {
            collectTypesFromConstant(*elem, structs, visited);
        }
    }
}

void collectDirectStructDeps(const TypePtr &type, std::set<std::string> &deps) {
    if (!type) {
        return;
    }
    if (type->kind == TypeKind::Struct) {
        deps.insert(type->name);
    } else if (type->kind == TypeKind::Array) {
        collectDirectStructDeps(type->element, deps);
    }
}

std::vector<TypePtr>
collectOrderedStructs(const Module &module) {
    std::map<std::string, TypePtr> structs;
    std::set<const Type *> visited;

    for (const auto &global : module.globals) {
        collectTypesFromType(global->type, structs, visited);
        if (global->initializer) {
            collectTypesFromConstant(*global->initializer, structs, visited);
        }
    }
    for (const auto &fn : module.functions) {
        collectTypesFromType(fn->resultType, structs, visited);
        for (const TypePtr &param : fn->paramTypes) {
            collectTypesFromType(param, structs, visited);
        }
        for (const auto &block : fn->blocks) {
            for (const auto &inst : block->instructions) {
                collectTypesFromType(inst->type, structs, visited);
                collectTypesFromType(inst->sourceType, structs, visited);
                for (Value *operand : inst->operands) {
                    if (operand != nullptr) {
                        collectTypesFromType(operand->type, structs, visited);
                        if (auto *c = dynamic_cast<const Constant *>(operand)) {
                            collectTypesFromConstant(*c, structs, visited);
                        }
                    }
                }
                for (const auto &inc : inst->incoming) {
                    if (inc.first != nullptr) {
                        collectTypesFromType(inc.first->type, structs, visited);
                    }
                }
            }
        }
    }

    std::vector<TypePtr> ordered;
    std::set<std::string> emitted;
    std::set<std::string> visiting;

    std::function<void(const std::string &)> dfs = [&](const std::string &name) {
        if (emitted.count(name) != 0 || visiting.count(name) != 0) {
            return;
        }
        auto it = structs.find(name);
        if (it == structs.end()) {
            return;
        }
        visiting.insert(name);
        std::set<std::string> deps;
        for (const TypePtr &field : it->second->fields) {
            collectDirectStructDeps(field, deps);
        }
        for (const std::string &dep : deps) {
            if (dep != name) {
                dfs(dep);
            }
        }
        visiting.erase(name);
        emitted.insert(name);
        ordered.push_back(it->second);
    };

    for (const auto &entry : structs) {
        dfs(entry.first);
    }
    return ordered;
}

} // namespace

IRPrinter::IRPrinter(std::ostream &out) : out_(out) {}

void IRPrinter::printModule(const Module &module) {
    bool needBlank = false;
    if (!module.dataLayout.empty()) {
        out_ << "target datalayout = \"" << module.dataLayout << "\"\n";
        needBlank = true;
    }
    if (!module.targetTriple.empty()) {
        out_ << "target triple = \"" << module.targetTriple << "\"\n";
        needBlank = true;
    }

    std::vector<TypePtr> structs = collectOrderedStructs(module);
    if (!structs.empty()) {
        if (needBlank) {
            out_ << '\n';
        }
        for (const TypePtr &st : structs) {
            out_ << "%struct." << st->name << " = type ";
            if (st->isOpaque) {
                out_ << "opaque\n";
            } else if (st->fields.empty()) {
                out_ << "{}\n";
            } else {
                out_ << "{ ";
                for (std::size_t i = 0; i < st->fields.size(); ++i) {
                    if (i > 0) {
                        out_ << ", ";
                    }
                    out_ << formatType(st->fields[i]);
                }
                out_ << " }\n";
            }
        }
        needBlank = true;
    }

    if (!module.globals.empty()) {
        if (needBlank) {
            out_ << '\n';
        }
        for (const auto &global : module.globals) {
            printGlobal(*global);
        }
        needBlank = true;
    }

    for (const auto &fn : module.functions) {
        if (needBlank) {
            out_ << '\n';
        }
        printFunction(*fn);
        needBlank = true;
    }
}

std::string IRPrinter::formatType(const TypePtr &type) const {
    if (!type) {
        return "void";
    }
    switch (type->kind) {
        case TypeKind::Void:
            return "void";
        case TypeKind::Int:
            return "i" + std::to_string(type->bitWidth);
        case TypeKind::Ptr:
            return "ptr";
        case TypeKind::Array:
            return "[" + std::to_string(type->length) + " x " +
                   formatType(type->element) + "]";
        case TypeKind::Struct:
            return "%struct." + type->name;
        case TypeKind::Function: {
            std::string out = formatType(type->result) + " (";
            for (std::size_t i = 0; i < type->params.size(); ++i) {
                if (i > 0) {
                    out += ", ";
                }
                out += formatType(type->params[i]);
            }
            out += ")";
            return out;
        }
    }
    return "void";
}

void IRPrinter::printType(const TypePtr &type) { out_ << formatType(type); }

std::string IRPrinter::formatConstant(const Constant &constant) const {
    switch (constant.constantKind) {
        case ConstantKind::Int: {
            if (constant.bitWidth == 1) {
                return (constant.intValue & 1) ? "true" : "false";
            }
            std::uint64_t val = constant.intValue;
            if (constant.bitWidth > 0 && constant.bitWidth < 64) {
                val &= (std::uint64_t{1} << constant.bitWidth) - 1;
            }
            return std::to_string(val);
        }
        case ConstantKind::Null:
            return "null";
        case ConstantKind::Undef:
            return "undef";
        case ConstantKind::Array: {
            std::string out = "[";
            for (std::size_t i = 0; i < constant.elements.size(); ++i) {
                if (i > 0) {
                    out += ", ";
                }
                out += formatType(constant.elements[i]->type) + " " +
                       formatConstant(*constant.elements[i]);
            }
            out += "]";
            return out;
        }
        case ConstantKind::Struct: {
            std::string out = "{ ";
            for (std::size_t i = 0; i < constant.elements.size(); ++i) {
                if (i > 0) {
                    out += ", ";
                }
                out += formatType(constant.elements[i]->type) + " " +
                       formatConstant(*constant.elements[i]);
            }
            out += " }";
            return out;
        }
        case ConstantKind::String: {
            if (constant.stringGlobal) {
                return "@" + constant.stringGlobal->name;
            }
            return "c\"" + escapeLLVMString(constant.stringValue) + "\\00\"";
        }
    }
    return "undef";
}

void IRPrinter::printConstant(const Constant &constant) {
    out_ << formatConstant(constant);
}

void IRPrinter::printGlobal(const GlobalVariable &global) {
    out_ << '@' << global.name << " = ";
    if (!global.initializer) {
        out_ << "external " << (global.isConstant ? "constant " : "global ")
             << formatType(global.type) << '\n';
        return;
    }

    if (global.initializer->constantKind == ConstantKind::String) {
        out_ << "private unnamed_addr constant " << formatType(global.type)
             << " c\"" << escapeLLVMString(global.initializer->stringValue)
             << "\\00\"\n";
        return;
    }

    out_ << (global.isConstant ? "constant " : "global ")
         << formatType(global.type) << ' '
         << formatConstant(*global.initializer) << '\n';
}

void IRPrinter::assignUnnamedSlots(const Function &function) {
    slotNames_.clear();
    unsigned nextSlot = 0;
    for (const auto &arg : function.arguments) {
        if (!arg->hasName) {
            slotNames_[arg.get()] = std::to_string(nextSlot++);
        }
    }
    for (const auto &block : function.blocks) {
        if (!block->hasName) {
            slotNames_[block.get()] = std::to_string(nextSlot++);
        }
        for (const auto &inst : block->instructions) {
            if (!inst->hasName && inst->type && !inst->type->isVoid()) {
                slotNames_[inst.get()] = std::to_string(nextSlot++);
            }
        }
    }
}

std::string IRPrinter::localNameOf(const Value &value) const {
    if (value.hasName) {
        return value.name;
    }
    auto it = slotNames_.find(&value);
    if (it != slotNames_.end()) {
        return it->second;
    }
    return "unnamed";
}

std::string IRPrinter::printValue(const Value &value) {
    if (auto *constant = dynamic_cast<const Constant *>(&value)) {
        return formatConstant(*constant);
    }
    if (dynamic_cast<const Function *>(&value) != nullptr ||
        dynamic_cast<const GlobalVariable *>(&value) != nullptr) {
        return "@" + value.name;
    }
    return "%" + localNameOf(value);
}

void IRPrinter::printFunction(const Function &function) {
    if (function.isDeclaration) {
        out_ << "declare " << formatType(function.resultType) << " @"
             << function.name << '(';
        for (std::size_t i = 0; i < function.paramTypes.size(); ++i) {
            if (i > 0) {
                out_ << ", ";
            }
            out_ << formatType(function.paramTypes[i]);
        }
        if (function.isVarArg) {
            if (!function.paramTypes.empty()) {
                out_ << ", ";
            }
            out_ << "...";
        }
        out_ << ")\n";
        return;
    }

    assignUnnamedSlots(function);
    out_ << "define " << formatType(function.resultType) << " @"
         << function.name << '(';
    for (std::size_t i = 0; i < function.arguments.size(); ++i) {
        if (i > 0) {
            out_ << ", ";
        }
        out_ << formatType(function.arguments[i]->type) << " %"
             << localNameOf(*function.arguments[i]);
    }
    if (function.isVarArg) {
        if (!function.arguments.empty()) {
            out_ << ", ";
        }
        out_ << "...";
    }
    out_ << ") {\n";
    for (const auto &block : function.blocks) {
        printBasicBlock(*block);
    }
    out_ << "}\n";
}

void IRPrinter::printBasicBlock(const BasicBlock &block) {
    out_ << localNameOf(block) << ":\n";
    for (const auto &inst : block.instructions) {
        out_ << "  ";
        printInstruction(*inst);
        out_ << '\n';
    }
}

void IRPrinter::printInstruction(const Instruction &inst) {
    switch (inst.opcode) {
        case Opcode::Alloca:
            out_ << '%' << localNameOf(inst) << " = alloca "
                 << formatType(inst.sourceType);
            return;
        case Opcode::Load:
            out_ << '%' << localNameOf(inst) << " = load "
                 << formatType(inst.type) << ", ptr "
                 << printValue(*inst.operands[0]);
            return;
        case Opcode::Store:
            out_ << "store " << formatType(inst.operands[0]->type) << ' '
                 << printValue(*inst.operands[0]) << ", ptr "
                 << printValue(*inst.operands[1]);
            return;
        case Opcode::Add:
        case Opcode::Sub:
        case Opcode::Mul:
        case Opcode::SDiv:
        case Opcode::UDiv:
        case Opcode::SRem:
        case Opcode::URem:
        case Opcode::Shl:
        case Opcode::LShr:
        case Opcode::AShr:
        case Opcode::And:
        case Opcode::Or:
        case Opcode::Xor:
            out_ << '%' << localNameOf(inst) << " = "
                 << binaryOpcodeText(inst.opcode) << ' '
                 << formatType(inst.type) << ' '
                 << printValue(*inst.operands[0]) << ", "
                 << printValue(*inst.operands[1]);
            return;
        case Opcode::ICmp:
            out_ << '%' << localNameOf(inst) << " = icmp "
                 << icmpPredText(inst.icmpPred) << ' '
                 << formatType(inst.operands[0]->type) << ' '
                 << printValue(*inst.operands[0]) << ", "
                 << printValue(*inst.operands[1]);
            return;
        case Opcode::ZExt:
        case Opcode::SExt:
        case Opcode::Trunc:
        case Opcode::BitCast:
        case Opcode::PtrToInt:
        case Opcode::IntToPtr:
            out_ << '%' << localNameOf(inst) << " = "
                 << castOpcodeText(inst.opcode) << ' '
                 << formatType(inst.operands[0]->type) << ' '
                 << printValue(*inst.operands[0]) << " to "
                 << formatType(inst.type);
            return;
        case Opcode::GetElementPtr:
            out_ << '%' << localNameOf(inst) << " = getelementptr "
                 << formatType(inst.sourceType) << ", ptr "
                 << printValue(*inst.operands[0]);
            for (std::size_t i = 1; i < inst.operands.size(); ++i) {
                out_ << ", " << formatType(inst.operands[i]->type) << ' '
                     << printValue(*inst.operands[i]);
            }
            return;
        case Opcode::Br:
            out_ << "br label %" << localNameOf(*inst.trueTarget);
            return;
        case Opcode::CondBr:
            out_ << "br i1 " << printValue(*inst.operands[0]) << ", label %"
                 << localNameOf(*inst.trueTarget) << ", label %"
                 << localNameOf(*inst.falseTarget);
            return;
        case Opcode::Phi:
            out_ << '%' << localNameOf(inst) << " = phi "
                 << formatType(inst.type) << ' ';
            for (std::size_t i = 0; i < inst.incoming.size(); ++i) {
                if (i > 0) {
                    out_ << ", ";
                }
                out_ << "[ " << printValue(*inst.incoming[i].first) << ", %"
                     << localNameOf(*inst.incoming[i].second) << " ]";
            }
            return;
        case Opcode::Ret:
            if (inst.operands.empty()) {
                out_ << "ret void";
            } else {
                out_ << "ret " << formatType(inst.operands[0]->type) << ' '
                     << printValue(*inst.operands[0]);
            }
            return;
        case Opcode::Unreachable:
            out_ << "unreachable";
            return;
        case Opcode::Call:
            if (inst.type && !inst.type->isVoid()) {
                out_ << '%' << localNameOf(inst) << " = ";
            }
            out_ << "call " << formatType(inst.callee->resultType);
            if (inst.callee->isVarArg) {
                out_ << " (";
                for (std::size_t i = 0; i < inst.callee->paramTypes.size(); ++i) {
                    if (i > 0) {
                        out_ << ", ";
                    }
                    out_ << formatType(inst.callee->paramTypes[i]);
                }
                if (!inst.callee->paramTypes.empty()) {
                    out_ << ", ";
                }
                out_ << "...)";
            }
            out_ << " @" << inst.callee->name << '(';
            for (std::size_t i = 0; i < inst.operands.size(); ++i) {
                if (i > 0) {
                    out_ << ", ";
                }
                out_ << formatType(inst.operands[i]->type) << ' '
                     << printValue(*inst.operands[i]);
            }
            out_ << ')';
            return;
    }
}

} // namespace rx::ir
