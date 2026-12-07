#include "ir_builder.hpp"

#include <cassert>
#include <cctype>
#include <utility>

namespace rx::ir {

namespace {

std::string sanitizeHint(const std::string &hint) {
    std::string clean;
    clean.reserve(hint.size());
    for (unsigned char ch : hint) {
        if (std::isalnum(ch) || ch == '_' || ch == '.' || ch == '$') {
            clean.push_back(static_cast<char>(ch));
        } else {
            clean.push_back('_');
        }
    }
    if (clean.empty() || std::isdigit(static_cast<unsigned char>(clean[0]))) {
        clean.insert(clean.begin(), 'v');
    }
    return clean;
}

} // namespace

IRBuilder::IRBuilder(Module &module) : module_(module) {}

TypePtr IRBuilder::voidTy() const { return Type::makeVoid(); }
TypePtr IRBuilder::intTy(unsigned bitWidth) const {
    return Type::makeInt(bitWidth);
}
TypePtr IRBuilder::ptrTy(TypePtr pointee) const {
    return Type::makePtr(std::move(pointee));
}
TypePtr IRBuilder::arrayTy(TypePtr element, std::uint64_t length) const {
    return Type::makeArray(std::move(element), length);
}
TypePtr IRBuilder::structTy(std::string name,
                            std::vector<TypePtr> fields) const {
    return Type::makeStruct(std::move(name), std::move(fields));
}
TypePtr IRBuilder::opaqueStructTy(std::string name) const {
    return Type::makeOpaqueStruct(std::move(name));
}
TypePtr IRBuilder::functionTy(TypePtr result,
                              std::vector<TypePtr> params) const {
    return Type::makeFunction(std::move(result), std::move(params));
}
TypePtr IRBuilder::i1Ty() const { return makeI1(); }
TypePtr IRBuilder::i8Ty() const { return makeI8(); }
TypePtr IRBuilder::i32Ty() const { return makeI32(); }

ConstantPtr IRBuilder::intConst(unsigned bitWidth, std::uint64_t value) const {
    auto constant = std::make_shared<Constant>();
    constant->constantKind = ConstantKind::Int;
    constant->type = Type::makeInt(bitWidth);
    constant->bitWidth = bitWidth;
    if (bitWidth > 0 && bitWidth < 64) {
        const std::uint64_t mask = (std::uint64_t{1} << bitWidth) - 1;
        constant->intValue = value & mask;
    } else {
        constant->intValue = value;
    }
    return module_.ownConstant(std::move(constant));
}

ConstantPtr IRBuilder::nullPtr() const {
    auto constant = std::make_shared<Constant>();
    constant->constantKind = ConstantKind::Null;
    constant->type = ptrTy();
    return module_.ownConstant(std::move(constant));
}

ConstantPtr IRBuilder::undefConst(TypePtr type) const {
    auto constant = std::make_shared<Constant>();
    constant->constantKind = ConstantKind::Undef;
    constant->type = std::move(type);
    return module_.ownConstant(std::move(constant));
}

ConstantPtr IRBuilder::arrayConst(TypePtr arrayType,
                                  std::vector<ConstantPtr> elements) const {
    auto constant = std::make_shared<Constant>();
    constant->constantKind = ConstantKind::Array;
    constant->type = std::move(arrayType);
    constant->elements = std::move(elements);
    return module_.ownConstant(std::move(constant));
}

ConstantPtr IRBuilder::structConst(TypePtr structType,
                                   std::vector<ConstantPtr> elements) const {
    auto constant = std::make_shared<Constant>();
    constant->constantKind = ConstantKind::Struct;
    constant->type = std::move(structType);
    constant->elements = std::move(elements);
    return module_.ownConstant(std::move(constant));
}

ConstantPtr IRBuilder::getGlobalString(const std::string &text) {
    for (const auto &entry : stringCache_) {
        if (entry.first == text) {
            return entry.second;
        }
    }

    auto strConst = std::make_shared<Constant>();
    strConst->constantKind = ConstantKind::String;
    strConst->type = ptrTy(i8Ty());
    strConst->stringValue = text;

    std::string globalName = ".str." + std::to_string(stringCounter_++);
    TypePtr arrayType = arrayTy(i8Ty(), text.size() + 1);
    GlobalVariable *global =
        createGlobalVariable(arrayType, globalName, true, strConst);

    // 非拥有 shared_ptr（由 Module::globals 持有所有权），避免重复释放
    strConst->stringGlobal =
        std::shared_ptr<GlobalVariable>(global, [](GlobalVariable *) {});

    ConstantPtr owned = module_.ownConstant(std::move(strConst));
    stringCache_.emplace_back(text, owned);
    return owned;
}

Function *IRBuilder::createFunction(TypePtr result, std::vector<TypePtr> params,
                                    const std::string &name, bool isDeclaration,
                                    bool isVarArg) {
    auto fn = std::make_unique<Function>();
    fn->name = name;
    fn->hasName = !name.empty();
    fn->resultType = result;
    fn->paramTypes = params;
    fn->type = functionTy(result, params);
    fn->isDeclaration = isDeclaration;
    fn->isVarArg = isVarArg;

    Function *raw = fn.get();
    fn->arguments.reserve(params.size());
    for (unsigned i = 0; i < params.size(); ++i) {
        auto arg = std::make_unique<Argument>();
        arg->parent = raw;
        arg->index = i;
        arg->type = params[i];
        arg->name = "arg" + std::to_string(i);
        arg->hasName = true;
        fn->arguments.push_back(std::move(arg));
    }

    return module_.addFunction(std::move(fn));
}

GlobalVariable *IRBuilder::createGlobalVariable(TypePtr type,
                                                const std::string &name,
                                                bool isConstant,
                                                ConstantPtr initializer) {
    auto global = std::make_unique<GlobalVariable>();
    global->type = std::move(type);
    global->name = name;
    global->hasName = !name.empty();
    global->isConstant = isConstant;
    global->initializer = std::move(initializer);
    return module_.addGlobal(std::move(global));
}

BasicBlock *IRBuilder::createBasicBlock(Function *parent, std::string name) {
    assert(parent != nullptr);
    std::string blockName = nextName(name.empty() ? "bb" : name);
    return parent->appendBlock(std::move(blockName));
}

void IRBuilder::setInsertPoint(BasicBlock *block) { insertPoint_ = block; }

BasicBlock *IRBuilder::insertPoint() const { return insertPoint_; }

Instruction *IRBuilder::createAlloca(TypePtr type, std::string name) {
    assert(insertPoint_ != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::Alloca;
    inst->sourceType = type;
    inst->type = ptrTy(std::move(type));
    inst->name = nextName(name.empty() ? "alloca" : name);
    inst->hasName = true;
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::createAllocaInEntry(Function *parent, TypePtr type,
                                            std::string name) {
    assert(parent != nullptr && parent->entryBlock() != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::Alloca;
    inst->sourceType = type;
    inst->type = ptrTy(std::move(type));
    inst->name = nextName(name.empty() ? "alloca" : name);
    inst->hasName = true;
    return parent->entryBlock()->prependAlloca(std::move(inst));
}

Instruction *IRBuilder::createLoad(TypePtr type, Value *pointer,
                                   std::string name) {
    assert(insertPoint_ != nullptr && pointer != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::Load;
    inst->type = std::move(type);
    inst->operands.push_back(pointer);
    inst->name = nextName(name);
    inst->hasName = true;
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::createStore(Value *value, Value *pointer) {
    assert(insertPoint_ != nullptr && value != nullptr && pointer != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::Store;
    inst->type = voidTy();
    inst->operands.push_back(value);
    inst->operands.push_back(pointer);
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::emitBinary(Opcode opcode, Value *lhs, Value *rhs,
                                   std::string name) {
    assert(insertPoint_ != nullptr && lhs != nullptr && rhs != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = opcode;
    inst->type = lhs->type;
    inst->operands.push_back(lhs);
    inst->operands.push_back(rhs);
    inst->name = nextName(name);
    inst->hasName = true;
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::createAdd(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::Add, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createSub(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::Sub, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createMul(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::Mul, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createSDiv(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::SDiv, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createUDiv(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::UDiv, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createSRem(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::SRem, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createURem(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::URem, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createShl(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::Shl, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createLShr(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::LShr, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createAShr(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::AShr, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createAnd(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::And, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createOr(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::Or, lhs, rhs, std::move(name));
}
Instruction *IRBuilder::createXor(Value *lhs, Value *rhs, std::string name) {
    return emitBinary(Opcode::Xor, lhs, rhs, std::move(name));
}

Instruction *IRBuilder::createICmp(ICmpPred pred, Value *lhs, Value *rhs,
                                   std::string name) {
    assert(insertPoint_ != nullptr && lhs != nullptr && rhs != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::ICmp;
    inst->icmpPred = pred;
    inst->type = i1Ty();
    inst->operands.push_back(lhs);
    inst->operands.push_back(rhs);
    inst->name = nextName(name);
    inst->hasName = true;
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::emitCast(Opcode opcode, Value *value, TypePtr dst,
                                 std::string name) {
    assert(insertPoint_ != nullptr && value != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = opcode;
    inst->type = std::move(dst);
    inst->operands.push_back(value);
    inst->name = nextName(name);
    inst->hasName = true;
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::createZExt(Value *value, TypePtr dst,
                                   std::string name) {
    return emitCast(Opcode::ZExt, value, std::move(dst), std::move(name));
}
Instruction *IRBuilder::createSExt(Value *value, TypePtr dst,
                                   std::string name) {
    return emitCast(Opcode::SExt, value, std::move(dst), std::move(name));
}
Instruction *IRBuilder::createTrunc(Value *value, TypePtr dst,
                                    std::string name) {
    return emitCast(Opcode::Trunc, value, std::move(dst), std::move(name));
}
Instruction *IRBuilder::createBitCast(Value *value, TypePtr dst,
                                      std::string name) {
    return emitCast(Opcode::BitCast, value, std::move(dst), std::move(name));
}
Instruction *IRBuilder::createPtrToInt(Value *value, TypePtr dst,
                                       std::string name) {
    return emitCast(Opcode::PtrToInt, value, std::move(dst), std::move(name));
}
Instruction *IRBuilder::createIntToPtr(Value *value, TypePtr dst,
                                       std::string name) {
    return emitCast(Opcode::IntToPtr, value, std::move(dst), std::move(name));
}

Instruction *IRBuilder::createGetElementPtr(TypePtr sourceType, Value *base,
                                            std::vector<Value *> indices,
                                            std::string name) {
    assert(insertPoint_ != nullptr && base != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::GetElementPtr;
    inst->sourceType = std::move(sourceType);
    inst->type = ptrTy();
    inst->operands.reserve(1 + indices.size());
    inst->operands.push_back(base);
    for (Value *idx : indices) {
        inst->operands.push_back(idx);
    }
    inst->name = nextName(name);
    inst->hasName = true;
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::createBr(BasicBlock *target) {
    assert(insertPoint_ != nullptr && target != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::Br;
    inst->type = voidTy();
    inst->trueTarget = target;
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::createCondBr(Value *condition, BasicBlock *thenBlock,
                                     BasicBlock *elseBlock) {
    assert(insertPoint_ != nullptr && condition != nullptr &&
           thenBlock != nullptr && elseBlock != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::CondBr;
    inst->type = voidTy();
    inst->operands.push_back(condition);
    inst->trueTarget = thenBlock;
    inst->falseTarget = elseBlock;
    return insertPoint_->append(std::move(inst));
}

Instruction *
IRBuilder::createPhi(TypePtr type,
                     std::vector<std::pair<Value *, BasicBlock *>> incoming,
                     std::string name) {
    assert(insertPoint_ != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::Phi;
    inst->type = std::move(type);
    inst->incoming = std::move(incoming);
    inst->name = nextName(name);
    inst->hasName = true;
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::createRet(Value *value) {
    assert(insertPoint_ != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::Ret;
    inst->type = voidTy();
    if (value != nullptr) {
        inst->operands.push_back(value);
    }
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::createUnreachable() {
    assert(insertPoint_ != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::Unreachable;
    inst->type = voidTy();
    return insertPoint_->append(std::move(inst));
}

Instruction *IRBuilder::createCall(Function *callee,
                                   std::vector<Value *> arguments,
                                   std::string name) {
    assert(insertPoint_ != nullptr && callee != nullptr);
    auto inst = std::make_unique<Instruction>();
    inst->opcode = Opcode::Call;
    inst->callee = callee;
    inst->type = callee->resultType ? callee->resultType : voidTy();
    inst->operands = std::move(arguments);
    if (!inst->type->isVoid()) {
        inst->name = nextName(name);
        inst->hasName = true;
    }
    return insertPoint_->append(std::move(inst));
}

std::string IRBuilder::nextName(const std::string &hint) {
    std::string prefix = hint.empty() ? "v" : sanitizeHint(hint);
    return prefix + "." + std::to_string(nameCounter_++);
}

Module &IRBuilder::module() { return module_; }

} // namespace rx::ir
