#include "ir_gen.hpp"

#include "../semantic/builtin/builtin_traits.hpp"
#include "../semantic/check/operators.hpp"
#include "../semantic/consteval/const_eval.hpp"
#include "../semantic/type/type_compare.hpp"

#include <algorithm>
#include <cassert>
#include <stdexcept>
#include <utility>

namespace rx::ir {

namespace {

std::uint32_t alignUp(std::uint32_t value, std::uint32_t align) {
    if (align <= 1) {
        return value;
    }
    return (value + align - 1) / align * align;
}

bool endsWith(const std::string &text, const std::string &suffix) {
    return text.size() >= suffix.size() &&
           text.compare(text.size() - suffix.size(), suffix.size(), suffix) ==
               0;
}

int hexDigitValue(char ch) {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return ch - 'a' + 10;
    }
    if (ch >= 'A' && ch <= 'F') {
        return ch - 'A' + 10;
    }
    return -1;
}

std::uint32_t parseIntLiteralValue(const std::string &text) {
    std::string body = text;
    if (endsWith(body, "usize") || endsWith(body, "isize")) {
        body.resize(body.size() - 5);
    } else if (endsWith(body, "u32") || endsWith(body, "i32")) {
        body.resize(body.size() - 3);
    }

    int base = 10;
    std::size_t offset = 0;
    if (body.size() >= 2 && body[0] == '0') {
        if (body[1] == 'x' || body[1] == 'X') {
            base = 16;
            offset = 2;
        } else if (body[1] == 'o' || body[1] == 'O') {
            base = 8;
            offset = 2;
        } else if (body[1] == 'b' || body[1] == 'B') {
            base = 2;
            offset = 2;
        }
    }

    std::uint64_t value = 0;
    for (std::size_t i = offset; i < body.size(); ++i) {
        if (body[i] == '_') {
            continue;
        }
        int d = hexDigitValue(body[i]);
        if (d >= 0) {
            value = value * static_cast<std::uint64_t>(base) +
                    static_cast<std::uint64_t>(d);
        }
    }
    return static_cast<std::uint32_t>(value & 0xFFFFFFFFULL);
}

} // namespace

IRGenerator::IRGenerator(semantic::SymbolTable &table,
                         const semantic::SemanticInfo &info)
    : table_(table), info_(info), builder_(module_) {
    vecIrType_ = builder_.structTy(
        "__rx_vec", {builder_.ptrTy(), builder_.i32Ty(), builder_.i32Ty()});
}

bool IRGenerator::isAggregate(const semantic::TypePtr &type) {
    if (!type) {
        return false;
    }
    return semantic::isStruct(type) || semantic::isArray(type) ||
           semantic::isVec(type);
}

bool IRGenerator::isZeroSized(const semantic::TypePtr &type) {
    if (!type) {
        return true;
    }
    return semantic::isUnit(type) || semantic::isNever(type);
}

TypePtr IRGenerator::irStorageType(const semantic::TypePtr &type) {
    if (!type) {
        return builder_.voidTy();
    }
    switch (type->kind) {
        case semantic::TypeKind::I32:
        case semantic::TypeKind::U32:
        case semantic::TypeKind::Isize:
        case semantic::TypeKind::Usize:
            return builder_.i32Ty();
        case semantic::TypeKind::Bool:
            return builder_.i8Ty();
        case semantic::TypeKind::Unit:
        case semantic::TypeKind::Never:
            return builder_.voidTy();
        case semantic::TypeKind::Reference:
        case semantic::TypeKind::Box:
            return builder_.ptrTy();
        case semantic::TypeKind::Vec:
            return vecIrType_;
        case semantic::TypeKind::Array:
            return builder_.arrayTy(irStorageType(type->inner), type->length);
        case semantic::TypeKind::Struct: {
            auto it = structIrTypes_.find(type->structId);
            if (it != structIrTypes_.end()) {
                return it->second;
            }
            const semantic::Symbol *sym = table_.lookupStruct(type->structId);
            std::string irName =
                sym ? ("rx_" + sym->name)
                    : ("rx_s" + std::to_string(type->structId));
            // 占位以防意外重入（实际合法 Rx 结构体值字段无环）
            structIrTypes_[type->structId] = builder_.opaqueStructTy(irName);
            std::vector<TypePtr> fieldTypes;
            if (sym != nullptr) {
                fieldTypes.reserve(sym->fields.size());
                for (const semantic::FieldInfo &field : sym->fields) {
                    fieldTypes.push_back(irStorageType(field.type));
                }
            }
            TypePtr resolved =
                builder_.structTy(std::move(irName), std::move(fieldTypes));
            structIrTypes_[type->structId] = resolved;
            return resolved;
        }
    }
    return builder_.voidTy();
}

IRGenerator::LayoutInfo IRGenerator::layoutOf(const semantic::TypePtr &type) {
    if (!type) {
        return {0, 1};
    }
    switch (type->kind) {
        case semantic::TypeKind::I32:
        case semantic::TypeKind::U32:
        case semantic::TypeKind::Isize:
        case semantic::TypeKind::Usize:
        case semantic::TypeKind::Reference:
        case semantic::TypeKind::Box:
            return {4, 4};
        case semantic::TypeKind::Bool:
            return {1, 1};
        case semantic::TypeKind::Unit:
        case semantic::TypeKind::Never:
            return {0, 1};
        case semantic::TypeKind::Vec:
            return {12, 4};
        case semantic::TypeKind::Array: {
            LayoutInfo elem = layoutOf(type->inner);
            return {static_cast<std::uint32_t>(elem.size * type->length),
                    elem.align};
        }
        case semantic::TypeKind::Struct: {
            auto it = structLayouts_.find(type->structId);
            if (it != structLayouts_.end()) {
                return it->second;
            }
            const semantic::Symbol *sym = table_.lookupStruct(type->structId);
            std::uint32_t offset = 0;
            std::uint32_t maxAlign = 1;
            if (sym != nullptr) {
                for (const semantic::FieldInfo &field : sym->fields) {
                    LayoutInfo fl = layoutOf(field.type);
                    offset = alignUp(offset, fl.align);
                    offset += fl.size;
                    maxAlign = std::max(maxAlign, fl.align);
                }
            }
            LayoutInfo info{alignUp(offset, maxAlign), maxAlign};
            structLayouts_[type->structId] = info;
            return info;
        }
    }
    return {0, 1};
}

std::uint32_t IRGenerator::sizeOf(const semantic::TypePtr &type) {
    return layoutOf(type).size;
}

std::uint32_t IRGenerator::alignOf(const semantic::TypePtr &type) {
    return layoutOf(type).align;
}

std::string IRGenerator::typeKey(const semantic::TypePtr &type) const {
    if (!type) {
        return "void";
    }
    switch (type->kind) {
        case semantic::TypeKind::I32:
            return "i32";
        case semantic::TypeKind::U32:
            return "u32";
        case semantic::TypeKind::Isize:
            return "isize";
        case semantic::TypeKind::Usize:
            return "usize";
        case semantic::TypeKind::Bool:
            return "bool";
        case semantic::TypeKind::Unit:
            return "unit";
        case semantic::TypeKind::Never:
            return "never";
        case semantic::TypeKind::Struct:
            return "s" + std::to_string(type->structId);
        case semantic::TypeKind::Reference:
            return std::string(type->mutability == semantic::Mutability::Mutable
                                   ? "rm_"
                                   : "rs_") +
                   typeKey(type->inner);
        case semantic::TypeKind::Array:
            return "a" + std::to_string(type->length) + "_" +
                   typeKey(type->inner);
        case semantic::TypeKind::Box:
            return "b_" + typeKey(type->inner);
        case semantic::TypeKind::Vec:
            return "v_" + typeKey(type->inner);
    }
    return "void";
}

// ===========================================================================
// 运行时声明与内建包装函数
// ===========================================================================

void IRGenerator::declareRuntimeFunctions() {
    fnPrintf_ = builder_.createFunction(builder_.i32Ty(), {builder_.ptrTy()},
                                        "printf", true, true);
    fnScanf_ = builder_.createFunction(builder_.i32Ty(), {builder_.ptrTy()},
                                       "scanf", true, true);
    fnMalloc_ = builder_.createFunction(builder_.ptrTy(), {builder_.i32Ty()},
                                        "malloc", true, false);
    fnMemcpy_ = builder_.createFunction(
        builder_.ptrTy(),
        {builder_.ptrTy(), builder_.ptrTy(), builder_.i32Ty()}, "memcpy", true,
        false);
    fnMemmove_ = builder_.createFunction(
        builder_.ptrTy(),
        {builder_.ptrTy(), builder_.ptrTy(), builder_.i32Ty()}, "memmove", true,
        false);
}

void IRGenerator::defineBuiltinIOFunctions() {
    // __rx_get_i32() -> i32
    fnGetI32_ =
        builder_.createFunction(builder_.i32Ty(), {}, "__rx_get_i32", false);
    {
        BasicBlock *entry = builder_.createBasicBlock(fnGetI32_, "entry");
        builder_.setInsertPoint(entry);
        Value *slot = builder_.createAlloca(builder_.i32Ty(), "val");
        builder_.createStore(builder_.intConst(32, 0).get(), slot);
        ConstantPtr fmt = builder_.getGlobalString("%d");
        builder_.createCall(fnScanf_, {fmt.get(), slot}, "scanf.res");
        Value *loaded = builder_.createLoad(builder_.i32Ty(), slot, "loaded");
        builder_.createRet(loaded);
    }

    // __rx_print_i32(i32) -> void
    fnPrintI32_ = builder_.createFunction(builder_.voidTy(), {builder_.i32Ty()},
                                          "__rx_print_i32", false);
    {
        BasicBlock *entry = builder_.createBasicBlock(fnPrintI32_, "entry");
        builder_.setInsertPoint(entry);
        ConstantPtr fmt = builder_.getGlobalString("%d");
        builder_.createCall(fnPrintf_, {fmt.get(), fnPrintI32_->arguments[0].get()},
                            "printf.res");
        builder_.createRet(nullptr);
    }

    // __rx_println_i32(i32) -> void
    fnPrintlnI32_ = builder_.createFunction(
        builder_.voidTy(), {builder_.i32Ty()}, "__rx_println_i32", false);
    {
        BasicBlock *entry = builder_.createBasicBlock(fnPrintlnI32_, "entry");
        builder_.setInsertPoint(entry);
        ConstantPtr fmt = builder_.getGlobalString("%d\n");
        builder_.createCall(
            fnPrintf_, {fmt.get(), fnPrintlnI32_->arguments[0].get()},
            "printf.res");
        builder_.createRet(nullptr);
    }
}

void IRGenerator::defineMainWrapper(Function *sourceMain) {
    Function *cMain =
        builder_.createFunction(builder_.i32Ty(), {}, "main", false);
    BasicBlock *entry = builder_.createBasicBlock(cMain, "entry");
    builder_.setInsertPoint(entry);
    if (sourceMain != nullptr) {
        builder_.createCall(sourceMain, {});
    }
    builder_.createRet(builder_.intConst(32, 0).get());
}

void IRGenerator::emitCopyBytes(Value *dstPtr, Value *srcPtr,
                                std::uint32_t bytes) {
    if (bytes == 0 || isTerminated()) {
        return;
    }
    builder_.createCall(
        fnMemmove_, {dstPtr, srcPtr, builder_.intConst(32, bytes).get()},
        "copy");
}

void IRGenerator::emitCopyBytesDynamic(Value *dstPtr, Value *srcPtr,
                                       Value *bytes) {
    if (isTerminated()) {
        return;
    }
    builder_.createCall(fnMemmove_, {dstPtr, srcPtr, bytes}, "copy");
}

// ===========================================================================
// 按需生成的 Clone / PartialEq / Vec 辅助函数
// ===========================================================================

void IRGenerator::emitCloneInto(const semantic::TypePtr &type, Value *srcPtr,
                                Value *dstPtr) {
    if (isZeroSized(type)) {
        return;
    }
    if (semantic::isInteger(type) || semantic::isBool(type) ||
        semantic::isReference(type)) {
        TypePtr storageTy = irStorageType(type);
        Value *val = builder_.createLoad(storageTy, srcPtr, "clone.val");
        builder_.createStore(val, dstPtr);
        return;
    }
    if (semantic::isBox(type)) {
        Function *fn = getOrCreateCloneFn(type);
        Value *clonedBox = builder_.createCall(fn, {srcPtr}, "clone.box");
        builder_.createStore(clonedBox, dstPtr);
        return;
    }
    // Aggregate: Struct / Array / Vec
    Function *fn = getOrCreateCloneFn(type);
    builder_.createCall(fn, {srcPtr, dstPtr});
}

Function *IRGenerator::getOrCreateCloneFn(const semantic::TypePtr &type) {
    std::string key = typeKey(type);
    auto it = cloneFnCache_.find(key);
    if (it != cloneFnCache_.end()) {
        return it->second;
    }

    BasicBlock *savedIP = builder_.insertPoint();
    Function *savedFn = currentFn_;

    bool agg = isAggregate(type);
    std::string fnName = "__rx_clone_" + key;
    Function *fn = nullptr;
    if (agg) {
        fn = builder_.createFunction(
            builder_.voidTy(), {builder_.ptrTy(), builder_.ptrTy()}, fnName);
    } else {
        fn = builder_.createFunction(irStorageType(type), {builder_.ptrTy()},
                                     fnName);
    }
    // 先缓存，支持递归结构体（如 struct Node { children: Vec<Node> }）
    cloneFnCache_[key] = fn;

    BasicBlock *entry = builder_.createBasicBlock(fn, "entry");
    builder_.setInsertPoint(entry);
    currentFn_ = fn;

    Value *srcPtr = fn->arguments[0].get();
    Value *dstPtr = agg ? fn->arguments[1].get() : nullptr;

    if (semantic::isBox(type)) {
        semantic::TypePtr elemType = type->inner;
        std::uint32_t elemSize = std::max<std::uint32_t>(1, sizeOf(elemType));
        Value *oldHeap =
            builder_.createLoad(builder_.ptrTy(), srcPtr, "box.old");
        Value *newHeap = builder_.createCall(
            fnMalloc_, {builder_.intConst(32, elemSize).get()}, "box.new");
        emitCloneInto(elemType, oldHeap, newHeap);
        builder_.createRet(newHeap);
    } else if (semantic::isVec(type)) {
        semantic::TypePtr elemType = type->inner;
        TypePtr elemIrTy = irStorageType(elemType);
        std::uint32_t elemSize = sizeOf(elemType);

        Value *srcDataField = builder_.createGetElementPtr(
            vecIrType_, srcPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 0).get()},
            "vec.src.data.ptr");
        Value *srcLenField = builder_.createGetElementPtr(
            vecIrType_, srcPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 1).get()},
            "vec.src.len.ptr");
        Value *srcData =
            builder_.createLoad(builder_.ptrTy(), srcDataField, "vec.src.data");
        Value *srcLen =
            builder_.createLoad(builder_.i32Ty(), srcLenField, "vec.src.len");

        Value *dstDataField = builder_.createGetElementPtr(
            vecIrType_, dstPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 0).get()},
            "vec.dst.data.ptr");
        Value *dstLenField = builder_.createGetElementPtr(
            vecIrType_, dstPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 1).get()},
            "vec.dst.len.ptr");
        Value *dstCapField = builder_.createGetElementPtr(
            vecIrType_, dstPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 2).get()},
            "vec.dst.cap.ptr");

        BasicBlock *emptyBB = builder_.createBasicBlock(fn, "vec.clone.empty");
        BasicBlock *nonEmptyBB =
            builder_.createBasicBlock(fn, "vec.clone.nonempty");
        BasicBlock *doneBB = builder_.createBasicBlock(fn, "vec.clone.done");

        Value *isEmpty = builder_.createICmp(
            ICmpPred::EQ, srcLen, builder_.intConst(32, 0).get(), "is.empty");
        builder_.createCondBr(isEmpty, emptyBB, nonEmptyBB);

        builder_.setInsertPoint(emptyBB);
        builder_.createStore(builder_.nullPtr().get(), dstDataField);
        builder_.createStore(builder_.intConst(32, 0).get(), dstLenField);
        builder_.createStore(builder_.intConst(32, 0).get(), dstCapField);
        builder_.createBr(doneBB);

        builder_.setInsertPoint(nonEmptyBB);
        Value *bytes = builder_.createMul(
            srcLen, builder_.intConst(32, elemSize).get(), "bytes");
        Value *newData = builder_.createCall(fnMalloc_, {bytes}, "new.data");
        builder_.createStore(newData, dstDataField);
        builder_.createStore(srcLen, dstLenField);
        builder_.createStore(srcLen, dstCapField);

        if (semantic::isCopy(table_, elemType)) {
            builder_.createCall(fnMemcpy_, {newData, srcData, bytes}, "copy");
            builder_.createBr(doneBB);
        } else {
            Value *idxSlot = builder_.createAllocaInEntry(
                fn, builder_.i32Ty(), "clone.idx");
            builder_.createStore(builder_.intConst(32, 0).get(), idxSlot);
            BasicBlock *loopCond =
                builder_.createBasicBlock(fn, "vec.clone.cond");
            BasicBlock *loopBody =
                builder_.createBasicBlock(fn, "vec.clone.body");
            builder_.createBr(loopCond);

            builder_.setInsertPoint(loopCond);
            Value *curIdx =
                builder_.createLoad(builder_.i32Ty(), idxSlot, "idx");
            Value *cmp =
                builder_.createICmp(ICmpPred::ULT, curIdx, srcLen, "cmp");
            builder_.createCondBr(cmp, loopBody, doneBB);

            builder_.setInsertPoint(loopBody);
            Value *srcElem = builder_.createGetElementPtr(
                elemIrTy, srcData, {curIdx}, "src.elem");
            Value *dstElem = builder_.createGetElementPtr(
                elemIrTy, newData, {curIdx}, "dst.elem");
            emitCloneInto(elemType, srcElem, dstElem);
            Value *nextIdx = builder_.createAdd(
                curIdx, builder_.intConst(32, 1).get(), "next.idx");
            builder_.createStore(nextIdx, idxSlot);
            builder_.createBr(loopCond);
        }

        builder_.setInsertPoint(doneBB);
        builder_.createRet(nullptr);
    } else if (semantic::isArray(type)) {
        semantic::TypePtr elemType = type->inner;
        std::uint64_t len = type->length;
        if (semantic::isCopy(table_, elemType)) {
            emitCopyBytes(dstPtr, srcPtr, sizeOf(type));
            builder_.createRet(nullptr);
        } else {
            TypePtr arrIrTy = irStorageType(type);
            Value *idxSlot = builder_.createAllocaInEntry(
                fn, builder_.i32Ty(), "arr.clone.idx");
            builder_.createStore(builder_.intConst(32, 0).get(), idxSlot);
            BasicBlock *condBB =
                builder_.createBasicBlock(fn, "arr.clone.cond");
            BasicBlock *bodyBB =
                builder_.createBasicBlock(fn, "arr.clone.body");
            BasicBlock *doneBB =
                builder_.createBasicBlock(fn, "arr.clone.done");
            builder_.createBr(condBB);

            builder_.setInsertPoint(condBB);
            Value *curIdx =
                builder_.createLoad(builder_.i32Ty(), idxSlot, "idx");
            Value *cmp = builder_.createICmp(
                ICmpPred::ULT, curIdx, builder_.intConst(32, len).get(), "cmp");
            builder_.createCondBr(cmp, bodyBB, doneBB);

            builder_.setInsertPoint(bodyBB);
            Value *srcElem = builder_.createGetElementPtr(
                arrIrTy, srcPtr, {builder_.intConst(32, 0).get(), curIdx},
                "src.elem");
            Value *dstElem = builder_.createGetElementPtr(
                arrIrTy, dstPtr, {builder_.intConst(32, 0).get(), curIdx},
                "dst.elem");
            emitCloneInto(elemType, srcElem, dstElem);
            Value *nextIdx = builder_.createAdd(
                curIdx, builder_.intConst(32, 1).get(), "next.idx");
            builder_.createStore(nextIdx, idxSlot);
            builder_.createBr(condBB);

            builder_.setInsertPoint(doneBB);
            builder_.createRet(nullptr);
        }
    } else if (semantic::isStruct(type)) {
        const semantic::Symbol *sym = table_.lookupStruct(type->structId);
        TypePtr stIrTy = irStorageType(type);
        if (sym != nullptr) {
            for (std::size_t i = 0; i < sym->fields.size(); ++i) {
                Value *srcF = builder_.createGetElementPtr(
                    stIrTy, srcPtr,
                    {builder_.intConst(32, 0).get(),
                     builder_.intConst(32, i).get()},
                    "src.f");
                Value *dstF = builder_.createGetElementPtr(
                    stIrTy, dstPtr,
                    {builder_.intConst(32, 0).get(),
                     builder_.intConst(32, i).get()},
                    "dst.f");
                emitCloneInto(sym->fields[i].type, srcF, dstF);
            }
        }
        builder_.createRet(nullptr);
    } else {
        // Scalar / &T
        Value *val =
            builder_.createLoad(irStorageType(type), srcPtr, "scalar.clone");
        builder_.createRet(val);
    }

    currentFn_ = savedFn;
    builder_.setInsertPoint(savedIP);
    return fn;
}

Value *IRGenerator::emitEqPtr(const semantic::TypePtr &type, Value *lhsPtr,
                              Value *rhsPtr) {
    if (isZeroSized(type)) {
        return builder_.intConst(8, 1).get();
    }
    if (semantic::isInteger(type) || semantic::isBool(type)) {
        TypePtr ty = irStorageType(type);
        Value *lv = builder_.createLoad(ty, lhsPtr, "eq.l");
        Value *rv = builder_.createLoad(ty, rhsPtr, "eq.r");
        Value *cmp = builder_.createICmp(ICmpPred::EQ, lv, rv, "eq.cmp");
        return builder_.createZExt(cmp, builder_.i8Ty(), "eq.b");
    }
    Function *fn = getOrCreateEqFn(type);
    return builder_.createCall(fn, {lhsPtr, rhsPtr}, "eq.res");
}

Function *IRGenerator::getOrCreateEqFn(const semantic::TypePtr &type) {
    std::string key = typeKey(type);
    auto it = eqFnCache_.find(key);
    if (it != eqFnCache_.end()) {
        return it->second;
    }

    BasicBlock *savedIP = builder_.insertPoint();
    Function *savedFn = currentFn_;

    std::string fnName = "__rx_eq_" + key;
    Function *fn = builder_.createFunction(
        builder_.i8Ty(), {builder_.ptrTy(), builder_.ptrTy()}, fnName);
    eqFnCache_[key] = fn;

    BasicBlock *entry = builder_.createBasicBlock(fn, "entry");
    builder_.setInsertPoint(entry);
    currentFn_ = fn;

    Value *lhsPtr = fn->arguments[0].get();
    Value *rhsPtr = fn->arguments[1].get();

    if (semantic::isInteger(type) || semantic::isBool(type)) {
        TypePtr ty = irStorageType(type);
        Value *lv = builder_.createLoad(ty, lhsPtr, "l");
        Value *rv = builder_.createLoad(ty, rhsPtr, "r");
        Value *cmp = builder_.createICmp(ICmpPred::EQ, lv, rv, "cmp");
        Value *res = builder_.createZExt(cmp, builder_.i8Ty(), "res");
        builder_.createRet(res);
    } else if (semantic::isReference(type) || semantic::isBox(type)) {
        Value *lp = builder_.createLoad(builder_.ptrTy(), lhsPtr, "lp");
        Value *rp = builder_.createLoad(builder_.ptrTy(), rhsPtr, "rp");
        Value *res = emitEqPtr(type->inner, lp, rp);
        builder_.createRet(res);
    } else if (semantic::isArray(type)) {
        semantic::TypePtr elemType = type->inner;
        TypePtr arrIrTy = irStorageType(type);
        std::uint64_t len = type->length;

        Value *idxSlot =
            builder_.createAllocaInEntry(fn, builder_.i32Ty(), "eq.idx");
        builder_.createStore(builder_.intConst(32, 0).get(), idxSlot);
        BasicBlock *condBB = builder_.createBasicBlock(fn, "arr.eq.cond");
        BasicBlock *bodyBB = builder_.createBasicBlock(fn, "arr.eq.body");
        BasicBlock *nextBB = builder_.createBasicBlock(fn, "arr.eq.next");
        BasicBlock *falseBB = builder_.createBasicBlock(fn, "arr.eq.false");
        BasicBlock *trueBB = builder_.createBasicBlock(fn, "arr.eq.true");
        builder_.createBr(condBB);

        builder_.setInsertPoint(condBB);
        Value *curIdx = builder_.createLoad(builder_.i32Ty(), idxSlot, "idx");
        Value *cmp = builder_.createICmp(
            ICmpPred::ULT, curIdx, builder_.intConst(32, len).get(), "cmp");
        builder_.createCondBr(cmp, bodyBB, trueBB);

        builder_.setInsertPoint(bodyBB);
        Value *le = builder_.createGetElementPtr(
            arrIrTy, lhsPtr, {builder_.intConst(32, 0).get(), curIdx}, "le");
        Value *re = builder_.createGetElementPtr(
            arrIrTy, rhsPtr, {builder_.intConst(32, 0).get(), curIdx}, "re");
        Value *elemEq = emitEqPtr(elemType, le, re);
        Value *elemEqI1 =
            builder_.createTrunc(elemEq, builder_.i1Ty(), "eq.i1");
        builder_.createCondBr(elemEqI1, nextBB, falseBB);

        builder_.setInsertPoint(nextBB);
        Value *nextIdx = builder_.createAdd(
            curIdx, builder_.intConst(32, 1).get(), "next");
        builder_.createStore(nextIdx, idxSlot);
        builder_.createBr(condBB);

        builder_.setInsertPoint(falseBB);
        builder_.createRet(builder_.intConst(8, 0).get());

        builder_.setInsertPoint(trueBB);
        builder_.createRet(builder_.intConst(8, 1).get());
    } else if (semantic::isVec(type)) {
        semantic::TypePtr elemType = type->inner;
        TypePtr elemIrTy = irStorageType(elemType);

        Value *lLenPtr = builder_.createGetElementPtr(
            vecIrType_, lhsPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 1).get()},
            "l.len.ptr");
        Value *rLenPtr = builder_.createGetElementPtr(
            vecIrType_, rhsPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 1).get()},
            "r.len.ptr");
        Value *lLen = builder_.createLoad(builder_.i32Ty(), lLenPtr, "l.len");
        Value *rLen = builder_.createLoad(builder_.i32Ty(), rLenPtr, "r.len");

        BasicBlock *lenOkBB = builder_.createBasicBlock(fn, "vec.eq.lenok");
        BasicBlock *condBB = builder_.createBasicBlock(fn, "vec.eq.cond");
        BasicBlock *bodyBB = builder_.createBasicBlock(fn, "vec.eq.body");
        BasicBlock *nextBB = builder_.createBasicBlock(fn, "vec.eq.next");
        BasicBlock *falseBB = builder_.createBasicBlock(fn, "vec.eq.false");
        BasicBlock *trueBB = builder_.createBasicBlock(fn, "vec.eq.true");

        Value *lenEq = builder_.createICmp(ICmpPred::EQ, lLen, rLen, "len.eq");
        builder_.createCondBr(lenEq, lenOkBB, falseBB);

        builder_.setInsertPoint(lenOkBB);
        Value *lDataPtr = builder_.createGetElementPtr(
            vecIrType_, lhsPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 0).get()},
            "l.data.ptr");
        Value *rDataPtr = builder_.createGetElementPtr(
            vecIrType_, rhsPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 0).get()},
            "r.data.ptr");
        Value *lData =
            builder_.createLoad(builder_.ptrTy(), lDataPtr, "l.data");
        Value *rData =
            builder_.createLoad(builder_.ptrTy(), rDataPtr, "r.data");
        Value *idxSlot =
            builder_.createAllocaInEntry(fn, builder_.i32Ty(), "vec.eq.idx");
        builder_.createStore(builder_.intConst(32, 0).get(), idxSlot);
        builder_.createBr(condBB);

        builder_.setInsertPoint(condBB);
        Value *curIdx = builder_.createLoad(builder_.i32Ty(), idxSlot, "idx");
        Value *cmp = builder_.createICmp(ICmpPred::ULT, curIdx, lLen, "cmp");
        builder_.createCondBr(cmp, bodyBB, trueBB);

        builder_.setInsertPoint(bodyBB);
        Value *le =
            builder_.createGetElementPtr(elemIrTy, lData, {curIdx}, "le");
        Value *re =
            builder_.createGetElementPtr(elemIrTy, rData, {curIdx}, "re");
        Value *elemEq = emitEqPtr(elemType, le, re);
        Value *elemEqI1 =
            builder_.createTrunc(elemEq, builder_.i1Ty(), "eq.i1");
        builder_.createCondBr(elemEqI1, nextBB, falseBB);

        builder_.setInsertPoint(nextBB);
        Value *nextIdx = builder_.createAdd(
            curIdx, builder_.intConst(32, 1).get(), "next");
        builder_.createStore(nextIdx, idxSlot);
        builder_.createBr(condBB);

        builder_.setInsertPoint(falseBB);
        builder_.createRet(builder_.intConst(8, 0).get());

        builder_.setInsertPoint(trueBB);
        builder_.createRet(builder_.intConst(8, 1).get());
    } else if (semantic::isStruct(type)) {
        const semantic::Symbol *sym = table_.lookupStruct(type->structId);
        TypePtr stIrTy = irStorageType(type);
        BasicBlock *falseBB = builder_.createBasicBlock(fn, "st.eq.false");

        if (sym != nullptr) {
            for (std::size_t i = 0; i < sym->fields.size(); ++i) {
                Value *lf = builder_.createGetElementPtr(
                    stIrTy, lhsPtr,
                    {builder_.intConst(32, 0).get(),
                     builder_.intConst(32, i).get()},
                    "lf");
                Value *rf = builder_.createGetElementPtr(
                    stIrTy, rhsPtr,
                    {builder_.intConst(32, 0).get(),
                     builder_.intConst(32, i).get()},
                    "rf");
                Value *feq = emitEqPtr(sym->fields[i].type, lf, rf);
                Value *feqI1 =
                    builder_.createTrunc(feq, builder_.i1Ty(), "feq.i1");
                BasicBlock *nextBB =
                    builder_.createBasicBlock(fn, "st.eq.next");
                builder_.createCondBr(feqI1, nextBB, falseBB);
                builder_.setInsertPoint(nextBB);
            }
        }
        builder_.createRet(builder_.intConst(8, 1).get());

        builder_.setInsertPoint(falseBB);
        builder_.createRet(builder_.intConst(8, 0).get());
    } else {
        builder_.createRet(builder_.intConst(8, 1).get());
    }

    currentFn_ = savedFn;
    builder_.setInsertPoint(savedIP);
    return fn;
}

Function *IRGenerator::getOrCreateVecPushFn(const semantic::TypePtr &elemType) {
    std::string key = typeKey(elemType);
    auto it = vecPushCache_.find(key);
    if (it != vecPushCache_.end()) {
        return it->second;
    }

    BasicBlock *savedIP = builder_.insertPoint();
    Function *savedFn = currentFn_;

    bool elemAgg = isAggregate(elemType);
    TypePtr elemIrTy = irStorageType(elemType);
    std::uint32_t elemSize = std::max<std::uint32_t>(1, sizeOf(elemType));

    std::string fnName = "__rx_vec_push_" + key;
    Function *fn = builder_.createFunction(
        builder_.voidTy(),
        {builder_.ptrTy(), elemAgg ? builder_.ptrTy() : elemIrTy}, fnName);
    vecPushCache_[key] = fn;

    BasicBlock *entry = builder_.createBasicBlock(fn, "entry");
    builder_.setInsertPoint(entry);
    currentFn_ = fn;

    Value *vecPtr = fn->arguments[0].get();
    Value *elemArg = fn->arguments[1].get();

    Value *dataField = builder_.createGetElementPtr(
        vecIrType_, vecPtr,
        {builder_.intConst(32, 0).get(), builder_.intConst(32, 0).get()},
        "data.ptr");
    Value *lenField = builder_.createGetElementPtr(
        vecIrType_, vecPtr,
        {builder_.intConst(32, 0).get(), builder_.intConst(32, 1).get()},
        "len.ptr");
    Value *capField = builder_.createGetElementPtr(
        vecIrType_, vecPtr,
        {builder_.intConst(32, 0).get(), builder_.intConst(32, 2).get()},
        "cap.ptr");

    Value *len = builder_.createLoad(builder_.i32Ty(), lenField, "len");
    Value *cap = builder_.createLoad(builder_.i32Ty(), capField, "cap");

    BasicBlock *growBB = builder_.createBasicBlock(fn, "vec.grow");
    BasicBlock *storeBB = builder_.createBasicBlock(fn, "vec.store");

    Value *needGrow = builder_.createICmp(ICmpPred::EQ, len, cap, "need.grow");
    builder_.createCondBr(needGrow, growBB, storeBB);

    // 扩容分支：cap = (cap == 0) ? 4 : cap * 2
    builder_.setInsertPoint(growBB);
    BasicBlock *zeroCapBB = builder_.createBasicBlock(fn, "vec.cap.zero");
    BasicBlock *doubleCapBB = builder_.createBasicBlock(fn, "vec.cap.double");
    BasicBlock *allocBB = builder_.createBasicBlock(fn, "vec.alloc");

    Value *isZeroCap = builder_.createICmp(
        ICmpPred::EQ, cap, builder_.intConst(32, 0).get(), "cap.is.zero");
    builder_.createCondBr(isZeroCap, zeroCapBB, doubleCapBB);

    builder_.setInsertPoint(zeroCapBB);
    builder_.createBr(allocBB);

    builder_.setInsertPoint(doubleCapBB);
    Value *doubled = builder_.createMul(
        cap, builder_.intConst(32, 2).get(), "cap.doubled");
    builder_.createBr(allocBB);

    builder_.setInsertPoint(allocBB);
    Value *newCap = builder_.createPhi(
        builder_.i32Ty(),
        {{builder_.intConst(32, 4).get(), zeroCapBB}, {doubled, doubleCapBB}},
        "new.cap");
    Value *newBytes = builder_.createMul(
        newCap, builder_.intConst(32, elemSize).get(), "new.bytes");
    Value *newData = builder_.createCall(fnMalloc_, {newBytes}, "new.data");

    BasicBlock *copyOldBB = builder_.createBasicBlock(fn, "vec.copy.old");
    BasicBlock *updateMetaBB = builder_.createBasicBlock(fn, "vec.update.meta");
    Value *hasOld = builder_.createICmp(
        ICmpPred::UGT, len, builder_.intConst(32, 0).get(), "has.old");
    builder_.createCondBr(hasOld, copyOldBB, updateMetaBB);

    builder_.setInsertPoint(copyOldBB);
    Value *oldData = builder_.createLoad(builder_.ptrTy(), dataField, "old.data");
    Value *oldBytes = builder_.createMul(
        len, builder_.intConst(32, elemSize).get(), "old.bytes");
    builder_.createCall(fnMemcpy_, {newData, oldData, oldBytes}, "copy.old");
    builder_.createBr(updateMetaBB);

    builder_.setInsertPoint(updateMetaBB);
    builder_.createStore(newData, dataField);
    builder_.createStore(newCap, capField);
    builder_.createBr(storeBB);

    // 写入新元素并 len++
    builder_.setInsertPoint(storeBB);
    Value *curData = builder_.createLoad(builder_.ptrTy(), dataField, "cur.data");
    Value *slot = builder_.createGetElementPtr(elemIrTy, curData, {len}, "slot");
    if (elemAgg) {
        emitCopyBytes(slot, elemArg, sizeOf(elemType));
    } else {
        builder_.createStore(elemArg, slot);
    }
    Value *newLen =
        builder_.createAdd(len, builder_.intConst(32, 1).get(), "new.len");
    builder_.createStore(newLen, lenField);
    builder_.createRet(nullptr);

    currentFn_ = savedFn;
    builder_.setInsertPoint(savedIP);
    return fn;
}

Function *
IRGenerator::getOrCreateVecRemoveFn(const semantic::TypePtr &elemType) {
    std::string key = typeKey(elemType);
    auto it = vecRemoveCache_.find(key);
    if (it != vecRemoveCache_.end()) {
        return it->second;
    }

    BasicBlock *savedIP = builder_.insertPoint();
    Function *savedFn = currentFn_;

    bool elemAgg = isAggregate(elemType);
    TypePtr elemIrTy = irStorageType(elemType);
    std::uint32_t elemSize = std::max<std::uint32_t>(1, sizeOf(elemType));

    std::string fnName = "__rx_vec_remove_" + key;
    Function *fn = nullptr;
    if (elemAgg) {
        // (ptr %sret, ptr %vec, i32 %idx) -> void
        fn = builder_.createFunction(
            builder_.voidTy(),
            {builder_.ptrTy(), builder_.ptrTy(), builder_.i32Ty()}, fnName);
    } else {
        // (ptr %vec, i32 %idx) -> elemIrTy
        fn = builder_.createFunction(
            elemIrTy, {builder_.ptrTy(), builder_.i32Ty()}, fnName);
    }
    vecRemoveCache_[key] = fn;

    BasicBlock *entry = builder_.createBasicBlock(fn, "entry");
    builder_.setInsertPoint(entry);
    currentFn_ = fn;

    Value *dstPtr = elemAgg ? fn->arguments[0].get() : nullptr;
    Value *vecPtr = fn->arguments[elemAgg ? 1 : 0].get();
    Value *idx = fn->arguments[elemAgg ? 2 : 1].get();

    Value *dataField = builder_.createGetElementPtr(
        vecIrType_, vecPtr,
        {builder_.intConst(32, 0).get(), builder_.intConst(32, 0).get()},
        "data.ptr");
    Value *lenField = builder_.createGetElementPtr(
        vecIrType_, vecPtr,
        {builder_.intConst(32, 0).get(), builder_.intConst(32, 1).get()},
        "len.ptr");

    Value *data = builder_.createLoad(builder_.ptrTy(), dataField, "data");
    Value *len = builder_.createLoad(builder_.i32Ty(), lenField, "len");
    Value *slot = builder_.createGetElementPtr(elemIrTy, data, {idx}, "slot");

    Value *removedScalar = nullptr;
    if (elemAgg) {
        emitCopyBytes(dstPtr, slot, sizeOf(elemType));
    } else {
        removedScalar = builder_.createLoad(elemIrTy, slot, "removed");
    }

    Value *newLen =
        builder_.createSub(len, builder_.intConst(32, 1).get(), "new.len");
    builder_.createStore(newLen, lenField);

    Value *tailCount = builder_.createSub(newLen, idx, "tail.count");
    BasicBlock *shiftBB = builder_.createBasicBlock(fn, "vec.shift");
    BasicBlock *doneBB = builder_.createBasicBlock(fn, "vec.remove.done");

    Value *needShift = builder_.createICmp(
        ICmpPred::UGT, tailCount, builder_.intConst(32, 0).get(), "need.shift");
    builder_.createCondBr(needShift, shiftBB, doneBB);

    builder_.setInsertPoint(shiftBB);
    Value *nextIdx =
        builder_.createAdd(idx, builder_.intConst(32, 1).get(), "next.idx");
    Value *srcSlot =
        builder_.createGetElementPtr(elemIrTy, data, {nextIdx}, "src.slot");
    Value *tailBytes = builder_.createMul(
        tailCount, builder_.intConst(32, elemSize).get(), "tail.bytes");
    builder_.createCall(fnMemmove_, {slot, srcSlot, tailBytes}, "shift");
    builder_.createBr(doneBB);

    builder_.setInsertPoint(doneBB);
    if (elemAgg) {
        builder_.createRet(nullptr);
    } else {
        builder_.createRet(removedScalar);
    }

    currentFn_ = savedFn;
    builder_.setInsertPoint(savedIP);
    return fn;
}

// ===========================================================================
// 模块顶层入口与用户函数声明/定义
// ===========================================================================

std::string IRGenerator::mangleFunction(const ast::FunctionItem &fn,
                                        semantic::StructId implStructId) const {
    if (implStructId == 0) {
        return "__rx_fn_" + fn.name;
    }
    const semantic::Symbol *sym = table_.lookupStruct(implStructId);
    std::string structName = sym ? sym->name : std::to_string(implStructId);
    return "__rx_impl_" + std::to_string(implStructId) + "_" + structName +
           "_" + fn.name;
}

Function *IRGenerator::declareUserFunction(const ast::FunctionItem &fn,
                                           semantic::StructId implStructId) {
    auto sigIt = info_.functionSigs.find(&fn);
    assert(sigIt != info_.functionSigs.end());
    const semantic::FunctionSigInfo &sig = sigIt->second;

    std::vector<TypePtr> paramTypes;
    TypePtr irRetType = builder_.voidTy();

    if (isAggregate(sig.returnType)) {
        paramTypes.push_back(builder_.ptrTy()); // sret
        irRetType = builder_.voidTy();
    } else if (!isZeroSized(sig.returnType)) {
        irRetType = irStorageType(sig.returnType);
    }

    if (sig.selfParamType.has_value()) {
        if (isAggregate(*sig.selfParamType)) {
            paramTypes.push_back(builder_.ptrTy());
        } else {
            paramTypes.push_back(irStorageType(*sig.selfParamType));
        }
    }

    for (const semantic::TypePtr &paramType : sig.paramTypes) {
        if (isZeroSized(paramType)) {
            continue;
        }
        if (isAggregate(paramType)) {
            paramTypes.push_back(builder_.ptrTy());
        } else {
            paramTypes.push_back(irStorageType(paramType));
        }
    }

    std::string name = mangleFunction(fn, implStructId);
    Function *irFn =
        builder_.createFunction(irRetType, std::move(paramTypes), name, false);
    userFunctions_[&fn] = irFn;
    return irFn;
}

void IRGenerator::emitFunctionBody(const ast::FunctionItem &fn,
                                   semantic::StructId implStructId) {
    (void)implStructId;
    Function *irFn = userFunctions_.at(&fn);
    const semantic::FunctionSigInfo &sig = info_.functionSigs.at(&fn);

    currentFn_ = irFn;
    currentReturnType_ = sig.returnType;
    currentSelfType_ = sig.selfType;
    sretPtr_ = nullptr;
    scopes_.clear();
    loopStack_.clear();

    BasicBlock *entry = builder_.createBasicBlock(irFn, "entry");
    builder_.setInsertPoint(entry);
    pushScope();

    std::size_t argIndex = 0;
    if (isAggregate(sig.returnType)) {
        sretPtr_ = irFn->arguments[argIndex++].get();
    }

    if (sig.selfParamType.has_value()) {
        semantic::TypePtr selfParamTy = *sig.selfParamType;
        Value *argVal = irFn->arguments[argIndex++].get();
        Value *slot = builder_.createAllocaInEntry(
            irFn, irStorageType(selfParamTy), "self");
        if (isAggregate(selfParamTy)) {
            emitCopyBytes(slot, argVal, sizeOf(selfParamTy));
        } else {
            builder_.createStore(argVal, slot);
        }
        bindLocal("self", slot, selfParamTy);
    }

    for (std::size_t i = 0; i < fn.parameters.size(); ++i) {
        const semantic::TypePtr &paramTy = sig.paramTypes[i];
        const std::string &paramName = fn.parameters[i].binding.name;
        if (isZeroSized(paramTy)) {
            bindLocal(paramName, nullptr, paramTy);
            continue;
        }
        Value *argVal = irFn->arguments[argIndex++].get();
        Value *slot = builder_.createAllocaInEntry(irFn, irStorageType(paramTy),
                                                   paramName);
        if (isAggregate(paramTy)) {
            emitCopyBytes(slot, argVal, sizeOf(paramTy));
        } else {
            builder_.createStore(argVal, slot);
        }
        bindLocal(paramName, slot, paramTy);
    }

    if (sretPtr_ != nullptr) {
        emitInto(fn.body, sretPtr_, sig.returnType);
        if (!isTerminated()) {
            builder_.createRet(nullptr);
        }
    } else if (!isZeroSized(sig.returnType)) {
        Value *retVal = emitValue(fn.body, sig.returnType);
        if (!isTerminated()) {
            if (retVal != nullptr) {
                builder_.createRet(retVal);
            } else {
                builder_.createUnreachable();
            }
        }
    } else {
        emitValue(fn.body, sig.returnType);
        if (!isTerminated()) {
            if (semantic::isNever(sig.returnType)) {
                builder_.createUnreachable();
            } else {
                builder_.createRet(nullptr);
            }
        }
    }

    popScope();
    currentFn_ = nullptr;
    currentReturnType_ = nullptr;
    currentSelfType_ = nullptr;
    sretPtr_ = nullptr;
}

Module IRGenerator::generate(const ast::Program &program) {
    declareRuntimeFunctions();
    defineBuiltinIOFunctions();

    // 预构建所有结构体 IR 类型，保证结构完整
    for (const ast::ItemPtr &item : program.items) {
        if (auto *st = dynamic_cast<const ast::StructItem *>(item.get())) {
            if (const semantic::Symbol *sym = table_.lookupType(st->name)) {
                irStorageType(semantic::Type::makeStruct(sym->structId));
            }
        }
    }

    // Pass 1：先声明所有用户函数（顶层与 impl 方法），支持前向引用与相互递归
    std::vector<std::pair<const ast::FunctionItem *, semantic::StructId>>
        allFunctions;
    Function *sourceMain = nullptr;

    for (const ast::ItemPtr &item : program.items) {
        if (auto *fn = dynamic_cast<const ast::FunctionItem *>(item.get())) {
            Function *irFn = declareUserFunction(*fn, 0);
            allFunctions.emplace_back(fn, 0);
            if (fn->name == "main") {
                sourceMain = irFn;
            }
        } else if (auto *impl =
                       dynamic_cast<const ast::ImplItem *>(item.get())) {
            for (const ast::ItemPtr &assoc : impl->associatedItems) {
                if (auto *fn =
                        dynamic_cast<const ast::FunctionItem *>(assoc.get())) {
                    auto sigIt = info_.functionSigs.find(fn);
                    semantic::StructId sid =
                        (sigIt != info_.functionSigs.end() &&
                         sigIt->second.selfType &&
                         semantic::isStruct(sigIt->second.selfType))
                            ? sigIt->second.selfType->structId
                            : 0;
                    declareUserFunction(*fn, sid);
                    allFunctions.emplace_back(fn, sid);
                }
            }
        }
    }

    // Pass 2：生成各函数体
    for (const auto &[fn, sid] : allFunctions) {
        emitFunctionBody(*fn, sid);
    }

    // Pass 3：生成 C ABI 入口包装 `i32 @main()`
    defineMainWrapper(sourceMain);

    return std::move(module_);
}

// ===========================================================================
// 作用域与辅助
// ===========================================================================

void IRGenerator::pushScope() { scopes_.emplace_back(); }
void IRGenerator::popScope() { scopes_.pop_back(); }

void IRGenerator::bindLocal(const std::string &name, Value *allocaPtr,
                            semantic::TypePtr type) {
    scopes_.back()[name] = LocalVar{allocaPtr, std::move(type)};
}

const IRGenerator::LocalVar *
IRGenerator::lookupLocal(const std::string &name) const {
    for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        auto found = it->find(name);
        if (found != it->end()) {
            return &found->second;
        }
    }
    return nullptr;
}

bool IRGenerator::isTerminated() const {
    return builder_.insertPoint() == nullptr ||
           builder_.insertPoint()->hasTerminator();
}

Value *IRGenerator::coerceValue(Value *val, const semantic::TypePtr &from,
                                const semantic::TypePtr &to) {
    if (isTerminated() || val == nullptr || !from || !to) {
        return val;
    }
    if (semantic::sameType(from, to) || semantic::isNever(from) ||
        isZeroSized(to)) {
        return val;
    }
    if (semantic::isReference(from) && semantic::isReference(to)) {
        Value *curPtr = val;
        semantic::TypePtr curInner = from->inner;
        const semantic::TypePtr &targetInner = to->inner;
        while (curInner && !semantic::sameType(curInner, targetInner)) {
            if (semantic::isReference(curInner) || semantic::isBox(curInner)) {
                curPtr =
                    builder_.createLoad(builder_.ptrTy(), curPtr, "coerce.deref");
                curInner = curInner->inner;
            } else {
                break;
            }
        }
        return curPtr;
    }
    return val;
}

bool IRGenerator::isPlaceExpr(const ast::Expr &expr) const {
    if (auto *path = dynamic_cast<const ast::PathInExpr *>(&expr)) {
        if (info_.constPathSymbols.count(path) != 0) {
            return false;
        }
        if (path->segments.size() == 1) {
            const auto &seg = path->segments[0];
            if (seg.ident.kind == ast::PathSegmentKind::SelfValue) {
                return lookupLocal("self") != nullptr;
            }
            if (seg.ident.kind == ast::PathSegmentKind::Ident) {
                return lookupLocal(seg.ident.name) != nullptr;
            }
        }
        return false;
    }
    if (auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr)) {
        return unary->op == ast::UnaryOp::Dereference;
    }
    if (dynamic_cast<const ast::FieldAccessExpr *>(&expr) != nullptr ||
        dynamic_cast<const ast::IndexExpr *>(&expr) != nullptr) {
        return true;
    }
    return false;
}

// ===========================================================================
// 语句 lowering
// ===========================================================================

void IRGenerator::emitStmt(const ast::Stmt &stmt) {
    if (isTerminated()) {
        return;
    }
    if (dynamic_cast<const ast::EmptyStmt *>(&stmt) != nullptr) {
        return;
    }
    if (auto *letStmt = dynamic_cast<const ast::LetStmt *>(&stmt)) {
        emitLetStmt(*letStmt);
        return;
    }
    if (auto *exprStmt = dynamic_cast<const ast::ExprStmt *>(&stmt)) {
        emitValue(*exprStmt->expression);
        return;
    }
}

void IRGenerator::emitLetStmt(const ast::LetStmt &stmt) {
    auto it = info_.letBindingTypes.find(&stmt);
    semantic::TypePtr bindType =
        (it != info_.letBindingTypes.end()) ? it->second : nullptr;
    if (!bindType) {
        bindType = info_.exprType(stmt.initializer.get());
    }

    if (isZeroSized(bindType)) {
        emitValue(*stmt.initializer, bindType);
        if (!isTerminated()) {
            bindLocal(stmt.binding.name, nullptr, bindType);
        }
        return;
    }

    // 先分配新槽位，但必须在求值 initializer 之后再更新作用域绑定，
    // 这样 `let n = n + 4;` 在求值右边时仍读取旧的 `n`。
    Value *slot = builder_.createAllocaInEntry(
        currentFn_, irStorageType(bindType), stmt.binding.name);
    emitInto(*stmt.initializer, slot, bindType);
    if (!isTerminated()) {
        bindLocal(stmt.binding.name, slot, bindType);
    }
}

// ===========================================================================
// 表达式 lowering：emitValue / emitInto / emitPlace
// ===========================================================================

void IRGenerator::emitInto(const ast::Expr &expr, Value *dstPtr,
                           const semantic::TypePtr &expectedType) {
    if (isTerminated()) {
        return;
    }
    semantic::TypePtr rawTy = info_.rawExprType(&expr);
    semantic::TypePtr targetTy =
        expectedType ? expectedType : info_.exprType(&expr);
    if (!targetTy) {
        targetTy = rawTy;
    }

    if (isZeroSized(targetTy)) {
        emitValue(expr, targetTy);
        return;
    }

    if (!isAggregate(targetTy)) {
        Value *val = emitValue(expr, targetTy);
        if (!isTerminated() && val != nullptr && dstPtr != nullptr) {
            builder_.createStore(val, dstPtr);
        }
        return;
    }

    // Aggregate 类型：尽量直接写入 dstPtr，减少多余拷贝
    if (auto *stExpr = dynamic_cast<const ast::StructExpr *>(&expr)) {
        emitStructExpr(*stExpr, dstPtr);
        return;
    }
    if (auto *arrExpr = dynamic_cast<const ast::ArrayExpr *>(&expr)) {
        emitArrayExpr(*arrExpr, dstPtr, targetTy);
        return;
    }
    if (auto *callExpr = dynamic_cast<const ast::CallExpr *>(&expr)) {
        emitCall(*callExpr, dstPtr);
        return;
    }
    if (auto *blockExpr = dynamic_cast<const ast::BlockExpr *>(&expr)) {
        emitBlockExpr(*blockExpr, dstPtr, targetTy);
        return;
    }
    if (auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr)) {
        emitIfExpr(*ifExpr, dstPtr, targetTy);
        return;
    }
    if (auto *loopExpr = dynamic_cast<const ast::LoopExpr *>(&expr)) {
        emitLoopExpr(*loopExpr, dstPtr, targetTy);
        return;
    }
    if (isPlaceExpr(expr)) {
        Value *srcPtr = emitPlace(expr);
        if (!isTerminated() && srcPtr != nullptr && dstPtr != nullptr) {
            emitCopyBytes(dstPtr, srcPtr, sizeOf(targetTy));
        }
        return;
    }

    // 兜底：发散表达式（return / break / continue）等
    Value *val = emitValue(expr, targetTy);
    if (!isTerminated() && val != nullptr && dstPtr != nullptr &&
        val != dstPtr) {
        emitCopyBytes(dstPtr, val, sizeOf(targetTy));
    }
}

Value *IRGenerator::emitValue(const ast::Expr &expr,
                              const semantic::TypePtr &expectedType) {
    if (isTerminated()) {
        return nullptr;
    }
    semantic::TypePtr rawTy = info_.rawExprType(&expr);
    semantic::TypePtr targetTy =
        expectedType ? expectedType : info_.exprType(&expr);
    if (!targetTy) {
        targetTy = rawTy;
    }

    // Aggregate 表达式：分配临时栈槽并用 emitInto 初始化
    if (isAggregate(targetTy)) {
        Value *tmp = builder_.createAllocaInEntry(
            currentFn_, irStorageType(targetTy), "agg.tmp");
        emitInto(expr, tmp, targetTy);
        return isTerminated() ? nullptr : tmp;
    }

    Value *result = nullptr;
    if (auto *intLit = dynamic_cast<const ast::IntegerLiteralExpr *>(&expr)) {
        result = emitLiteralInt(*intLit);
    } else if (auto *boolLit =
                   dynamic_cast<const ast::BooleanLiteralExpr *>(&expr)) {
        result = builder_.intConst(8, boolLit->value ? 1 : 0).get();
    } else if (dynamic_cast<const ast::UnitExpr *>(&expr) != nullptr) {
        result = nullptr;
    } else if (auto *pathExpr = dynamic_cast<const ast::PathInExpr *>(&expr)) {
        result = emitPathValue(*pathExpr);
    } else if (auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr)) {
        result = emitUnary(*unary);
    } else if (auto *castExpr = dynamic_cast<const ast::CastExpr *>(&expr)) {
        result = emitCast(*castExpr);
    } else if (auto *binExpr = dynamic_cast<const ast::BinaryExpr *>(&expr)) {
        result = emitBinary(*binExpr);
    } else if (auto *callExpr = dynamic_cast<const ast::CallExpr *>(&expr)) {
        result = emitCall(*callExpr, nullptr);
    } else if (auto *fieldExpr =
                   dynamic_cast<const ast::FieldAccessExpr *>(&expr)) {
        Value *ptr = emitPlace(*fieldExpr);
        if (!isTerminated() && ptr != nullptr && !isZeroSized(rawTy)) {
            result = builder_.createLoad(irStorageType(rawTy), ptr, "field");
        }
    } else if (auto *indexExpr = dynamic_cast<const ast::IndexExpr *>(&expr)) {
        Value *ptr = emitPlace(*indexExpr);
        if (!isTerminated() && ptr != nullptr && !isZeroSized(rawTy)) {
            result = builder_.createLoad(irStorageType(rawTy), ptr, "elem");
        }
    } else if (auto *blockExpr = dynamic_cast<const ast::BlockExpr *>(&expr)) {
        return emitBlockExpr(*blockExpr, nullptr, targetTy);
    } else if (auto *ifExpr = dynamic_cast<const ast::IfExpr *>(&expr)) {
        return emitIfExpr(*ifExpr, nullptr, targetTy);
    } else if (auto *loopExpr = dynamic_cast<const ast::LoopExpr *>(&expr)) {
        return emitLoopExpr(*loopExpr, nullptr, targetTy);
    } else if (auto *whileExpr = dynamic_cast<const ast::WhileExpr *>(&expr)) {
        emitWhileExpr(*whileExpr);
        return nullptr;
    } else if (auto *breakExpr = dynamic_cast<const ast::BreakExpr *>(&expr)) {
        emitBreakExpr(*breakExpr);
        return nullptr;
    } else if (auto *contExpr =
                   dynamic_cast<const ast::ContinueExpr *>(&expr)) {
        emitContinueExpr(*contExpr);
        return nullptr;
    } else if (auto *retExpr = dynamic_cast<const ast::ReturnExpr *>(&expr)) {
        emitReturnExpr(*retExpr);
        return nullptr;
    } else if (auto *stExpr = dynamic_cast<const ast::StructExpr *>(&expr)) {
        // targetTy 为 Never/Unit 不太可能，但以防万一
        Value *tmp = builder_.createAllocaInEntry(
            currentFn_, irStorageType(rawTy), "struct.discard");
        emitStructExpr(*stExpr, tmp);
        return nullptr;
    } else if (auto *arrExpr = dynamic_cast<const ast::ArrayExpr *>(&expr)) {
        Value *tmp = builder_.createAllocaInEntry(
            currentFn_, irStorageType(rawTy), "arr.discard");
        emitArrayExpr(*arrExpr, tmp, rawTy);
        return nullptr;
    }

    if (isTerminated() || result == nullptr) {
        return nullptr;
    }
    return coerceValue(result, rawTy, targetTy);
}

std::pair<Value *, semantic::TypePtr>
IRGenerator::emitPlaceWithType(const ast::Expr &expr) {
    semantic::TypePtr rawTy = info_.rawExprType(&expr);
    if (isTerminated()) {
        return {nullptr, rawTy};
    }

    if (auto *path = dynamic_cast<const ast::PathInExpr *>(&expr)) {
        if (info_.constPathSymbols.count(path) == 0 &&
            path->segments.size() == 1) {
            const auto &seg = path->segments[0];
            const LocalVar *local = nullptr;
            if (seg.ident.kind == ast::PathSegmentKind::SelfValue) {
                local = lookupLocal("self");
            } else if (seg.ident.kind == ast::PathSegmentKind::Ident) {
                local = lookupLocal(seg.ident.name);
            }
            if (local != nullptr) {
                return {local->allocaPtr, local->type};
            }
        }
    }

    if (auto *unary = dynamic_cast<const ast::UnaryExpr *>(&expr)) {
        if (unary->op == ast::UnaryOp::Dereference) {
            semantic::TypePtr opTy = info_.rawExprType(unary->operand.get());
            Value *ptrVal = emitValue(*unary->operand, opTy);
            semantic::TypePtr innerTy = opTy ? opTy->inner : rawTy;
            return {ptrVal, innerTy};
        }
    }

    if (auto *field = dynamic_cast<const ast::FieldAccessExpr *>(&expr)) {
        auto [basePtr, baseTy] = emitPlaceWithType(*field->operand);
        if (isTerminated() || basePtr == nullptr) {
            return {nullptr, rawTy};
        }
        while (baseTy && !semantic::isStruct(baseTy)) {
            if (semantic::isReference(baseTy) || semantic::isBox(baseTy)) {
                basePtr =
                    builder_.createLoad(builder_.ptrTy(), basePtr, "deref");
                baseTy = baseTy->inner;
            } else {
                break;
            }
        }
        assert(baseTy && semantic::isStruct(baseTy));
        const semantic::Symbol *sym = table_.lookupStruct(baseTy->structId);
        std::size_t fieldIdx = 0;
        semantic::TypePtr fieldTy = rawTy;
        if (sym != nullptr) {
            for (std::size_t i = 0; i < sym->fields.size(); ++i) {
                if (sym->fields[i].name == field->field.ident.name) {
                    fieldIdx = i;
                    fieldTy = sym->fields[i].type;
                    break;
                }
            }
        }
        Value *fieldPtr = builder_.createGetElementPtr(
            irStorageType(baseTy), basePtr,
            {builder_.intConst(32, 0).get(),
             builder_.intConst(32, fieldIdx).get()},
            "field." + field->field.ident.name);
        return {fieldPtr, fieldTy};
    }

    if (auto *index = dynamic_cast<const ast::IndexExpr *>(&expr)) {
        auto [basePtr, baseTy] = emitPlaceWithType(*index->operand);
        if (isTerminated() || basePtr == nullptr) {
            return {nullptr, rawTy};
        }
        while (baseTy && !semantic::isArray(baseTy) &&
               !semantic::isVec(baseTy)) {
            if (semantic::isReference(baseTy) || semantic::isBox(baseTy)) {
                basePtr =
                    builder_.createLoad(builder_.ptrTy(), basePtr, "deref");
                baseTy = baseTy->inner;
            } else {
                break;
            }
        }
        // base 求值完成后再求值 index（左到右顺序）
        Value *idxVal = emitValue(
            *index->index,
            semantic::Type::makeScalar(semantic::TypeKind::Usize));
        if (isTerminated() || idxVal == nullptr) {
            return {nullptr, rawTy};
        }
        if (semantic::isArray(baseTy)) {
            Value *elemPtr = builder_.createGetElementPtr(
                irStorageType(baseTy), basePtr,
                {builder_.intConst(32, 0).get(), idxVal}, "arr.elem");
            return {elemPtr, baseTy->inner};
        }
        assert(baseTy && semantic::isVec(baseTy));
        Value *dataField = builder_.createGetElementPtr(
            vecIrType_, basePtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, 0).get()},
            "vec.data.ptr");
        Value *dataPtr =
            builder_.createLoad(builder_.ptrTy(), dataField, "vec.data");
        Value *elemPtr = builder_.createGetElementPtr(
            irStorageType(baseTy->inner), dataPtr, {idxVal}, "vec.elem");
        return {elemPtr, baseTy->inner};
    }

    // 值表达式物化到入口块临时栈槽（保证临时变量生命周期延续至函数返回）
    if (isZeroSized(rawTy)) {
        emitValue(expr, rawTy);
        return {nullptr, rawTy};
    }
    Value *tmp = builder_.createAllocaInEntry(currentFn_, irStorageType(rawTy),
                                              "temp");
    emitInto(expr, tmp, rawTy);
    return {isTerminated() ? nullptr : tmp, rawTy};
}

Value *IRGenerator::emitPlace(const ast::Expr &expr) {
    return emitPlaceWithType(expr).first;
}

// ===========================================================================
// 具体表达式实现
// ===========================================================================

Value *IRGenerator::emitLiteralInt(const ast::IntegerLiteralExpr &expr) {
    std::uint32_t val = parseIntLiteralValue(expr.value);
    return builder_.intConst(32, val).get();
}

Value *IRGenerator::emitPathValue(const ast::PathInExpr &expr) {
    auto constIt = info_.constPathSymbols.find(&expr);
    if (constIt != info_.constPathSymbols.end()) {
        const semantic::Symbol *sym = constIt->second;
        semantic::Diagnostic tmpDiag;
        semantic::TypePtr selfTy =
            sym->implTarget != 0 ? semantic::Type::makeStruct(sym->implTarget)
                                 : nullptr;
        semantic::TypePtr expectedTy = info_.rawExprType(&expr);
        auto evaluated = semantic::evaluateConst(
            table_, tmpDiag, sym->constant->value, expectedTy, selfTy);
        assert(evaluated.has_value());
        if (semantic::isBool(evaluated->type)) {
            return builder_.intConst(8, evaluated->boolValue ? 1 : 0).get();
        }
        return builder_.intConst(32, evaluated->intValue & 0xFFFFFFFFULL).get();
    }

    Value *ptr = emitPlace(expr);
    semantic::TypePtr rawTy = info_.rawExprType(&expr);
    if (isTerminated() || ptr == nullptr || isZeroSized(rawTy)) {
        return nullptr;
    }
    return builder_.createLoad(irStorageType(rawTy), ptr, "load");
}

Value *IRGenerator::emitUnary(const ast::UnaryExpr &expr) {
    switch (expr.op) {
        case ast::UnaryOp::Dereference: {
            Value *ptr = emitPlace(expr);
            semantic::TypePtr rawTy = info_.rawExprType(&expr);
            if (isTerminated() || ptr == nullptr || isZeroSized(rawTy)) {
                return nullptr;
            }
            return builder_.createLoad(irStorageType(rawTy), ptr, "deref.val");
        }
        case ast::UnaryOp::Borrow:
        case ast::UnaryOp::BorrowMut: {
            return emitPlace(*expr.operand);
        }
        case ast::UnaryOp::DoubleBorrow:
        case ast::UnaryOp::DoubleBorrowMut: {
            Value *innerPtr = emitPlace(*expr.operand);
            if (isTerminated() || innerPtr == nullptr) {
                return nullptr;
            }
            Value *outerSlot = builder_.createAllocaInEntry(
                currentFn_, builder_.ptrTy(), "dblref");
            builder_.createStore(innerPtr, outerSlot);
            return outerSlot;
        }
        case ast::UnaryOp::Negate: {
            semantic::TypePtr opTy = info_.rawExprType(expr.operand.get());
            Value *val = emitValue(*expr.operand, opTy);
            if (isTerminated() || val == nullptr) {
                return nullptr;
            }
            if (semantic::isReference(opTy)) {
                val = builder_.createLoad(builder_.i32Ty(), val, "ref.val");
            }
            return builder_.createSub(builder_.intConst(32, 0).get(), val,
                                      "neg");
        }
        case ast::UnaryOp::LogicalNot: {
            semantic::TypePtr opTy = info_.rawExprType(expr.operand.get());
            Value *val = emitValue(*expr.operand, opTy);
            if (isTerminated() || val == nullptr) {
                return nullptr;
            }
            semantic::TypePtr scalarTy = opTy;
            if (semantic::isReference(opTy)) {
                scalarTy = opTy->inner;
                val = builder_.createLoad(irStorageType(scalarTy), val,
                                          "ref.val");
            }
            if (semantic::isBool(scalarTy)) {
                return builder_.createXor(val, builder_.intConst(8, 1).get(),
                                          "lnot");
            }
            return builder_.createXor(
                val, builder_.intConst(32, 0xFFFFFFFFULL).get(), "bnot");
        }
    }
    return nullptr;
}

Value *IRGenerator::emitCast(const ast::CastExpr &expr) {
    semantic::TypePtr fromTy = info_.rawExprType(expr.operand.get());
    semantic::TypePtr toTy = info_.rawExprType(&expr);
    Value *val = emitValue(*expr.operand, fromTy);
    if (isTerminated() || val == nullptr) {
        return nullptr;
    }
    if (semantic::isBool(fromTy) && semantic::isInteger(toTy)) {
        return builder_.createZExt(val, builder_.i32Ty(), "b2i");
    }
    // 所有整数均为 32 位，位模式不变
    return val;
}

Value *IRGenerator::emitShortCircuit(const ast::BinaryExpr &expr) {
    bool isAnd = (expr.op == ast::BinaryOp::LogicalAnd);
    semantic::TypePtr boolTy =
        semantic::Type::makeScalar(semantic::TypeKind::Bool);

    Value *resSlot =
        builder_.createAllocaInEntry(currentFn_, builder_.i8Ty(), "sc.res");

    Value *lhs = emitValue(*expr.left, boolTy);
    if (isTerminated() || lhs == nullptr) {
        return nullptr;
    }
    Value *lhsI1 = builder_.createTrunc(lhs, builder_.i1Ty(), "sc.lhs");

    BasicBlock *rhsBB = builder_.createBasicBlock(currentFn_, "sc.rhs");
    BasicBlock *shortBB = builder_.createBasicBlock(currentFn_, "sc.short");
    BasicBlock *mergeBB = builder_.createBasicBlock(currentFn_, "sc.merge");

    if (isAnd) {
        builder_.createCondBr(lhsI1, rhsBB, shortBB);
    } else {
        builder_.createCondBr(lhsI1, shortBB, rhsBB);
    }

    builder_.setInsertPoint(shortBB);
    builder_.createStore(builder_.intConst(8, isAnd ? 0 : 1).get(), resSlot);
    builder_.createBr(mergeBB);

    builder_.setInsertPoint(rhsBB);
    Value *rhs = emitValue(*expr.right, boolTy);
    if (!isTerminated()) {
        builder_.createStore(rhs, resSlot);
        builder_.createBr(mergeBB);
    }

    builder_.setInsertPoint(mergeBB);
    return builder_.createLoad(builder_.i8Ty(), resSlot, "sc.val");
}

Value *IRGenerator::emitAssignment(const ast::BinaryExpr &expr) {
    // 规范要求普通赋值右操作数先求值，再求目标地址，再写入
    semantic::TypePtr lhsTy = info_.rawExprType(expr.left.get());

    if (isAggregate(lhsTy)) {
        Value *rhsTmp = builder_.createAllocaInEntry(
            currentFn_, irStorageType(lhsTy), "assign.rhs");
        emitInto(*expr.right, rhsTmp, lhsTy);
        if (isTerminated()) {
            return nullptr;
        }
        Value *dstPtr = emitPlace(*expr.left);
        if (isTerminated() || dstPtr == nullptr) {
            return nullptr;
        }
        emitCopyBytes(dstPtr, rhsTmp, sizeOf(lhsTy));
        return nullptr;
    }

    Value *rhsVal = emitValue(*expr.right, lhsTy);
    if (isTerminated()) {
        return nullptr;
    }
    Value *dstPtr = emitPlace(*expr.left);
    if (isTerminated() || dstPtr == nullptr || isZeroSized(lhsTy)) {
        return nullptr;
    }
    builder_.createStore(rhsVal, dstPtr);
    return nullptr;
}

Value *IRGenerator::emitCompoundAssignment(const ast::BinaryExpr &expr) {
    // 规范：先求右操作数，再求目标地址，再读旧值、运算、写回
    semantic::TypePtr lhsTy = info_.rawExprType(expr.left.get());
    semantic::TypePtr rhsRawTy = info_.rawExprType(expr.right.get());

    Value *rhsVal = emitValue(*expr.right, rhsRawTy);
    if (isTerminated() || rhsVal == nullptr) {
        return nullptr;
    }
    Value *dstPtr = emitPlace(*expr.left);
    if (isTerminated() || dstPtr == nullptr) {
        return nullptr;
    }

    // 右操作数为共享标量引用时，在执行运算时解引用读取标量
    if (semantic::isReference(rhsRawTy)) {
        rhsVal = builder_.createLoad(irStorageType(rhsRawTy->inner), rhsVal,
                                     "rhs.deref");
    }

    TypePtr lhsIrTy = irStorageType(lhsTy);
    Value *oldVal = builder_.createLoad(lhsIrTy, dstPtr, "lhs.old");
    bool isSigned = semantic::isSignedInteger(lhsTy);
    Value *newVal = nullptr;

    switch (expr.op) {
        case ast::BinaryOp::AddAssign:
            newVal = builder_.createAdd(oldVal, rhsVal, "add");
            break;
        case ast::BinaryOp::SubtractAssign:
            newVal = builder_.createSub(oldVal, rhsVal, "sub");
            break;
        case ast::BinaryOp::MultiplyAssign:
            newVal = builder_.createMul(oldVal, rhsVal, "mul");
            break;
        case ast::BinaryOp::DivideAssign:
            newVal = isSigned ? builder_.createSDiv(oldVal, rhsVal, "sdiv")
                              : builder_.createUDiv(oldVal, rhsVal, "udiv");
            break;
        case ast::BinaryOp::RemainderAssign:
            newVal = isSigned ? builder_.createSRem(oldVal, rhsVal, "srem")
                              : builder_.createURem(oldVal, rhsVal, "urem");
            break;
        case ast::BinaryOp::BitwiseAndAssign:
            newVal = builder_.createAnd(oldVal, rhsVal, "and");
            break;
        case ast::BinaryOp::BitwiseOrAssign:
            newVal = builder_.createOr(oldVal, rhsVal, "or");
            break;
        case ast::BinaryOp::BitwiseXorAssign:
            newVal = builder_.createXor(oldVal, rhsVal, "xor");
            break;
        case ast::BinaryOp::ShiftLeftAssign: {
            Value *amt = builder_.createAnd(
                rhsVal, builder_.intConst(32, 31).get(), "shamt");
            newVal = builder_.createShl(oldVal, amt, "shl");
            break;
        }
        case ast::BinaryOp::ShiftRightAssign: {
            Value *amt = builder_.createAnd(
                rhsVal, builder_.intConst(32, 31).get(), "shamt");
            newVal = isSigned ? builder_.createAShr(oldVal, amt, "ashr")
                              : builder_.createLShr(oldVal, amt, "lshr");
            break;
        }
        default:
            break;
    }

    if (newVal != nullptr) {
        builder_.createStore(newVal, dstPtr);
    }
    return nullptr;
}

Value *IRGenerator::emitBinary(const ast::BinaryExpr &expr) {
    if (semantic::Operators::isAssignment(expr.op)) {
        return emitAssignment(expr);
    }
    if (semantic::Operators::isCompoundAssignment(expr.op)) {
        return emitCompoundAssignment(expr);
    }
    if (expr.op == ast::BinaryOp::LogicalAnd ||
        expr.op == ast::BinaryOp::LogicalOr) {
        return emitShortCircuit(expr);
    }

    semantic::TypePtr lhsTy = info_.rawExprType(expr.left.get());
    semantic::TypePtr rhsTy = info_.rawExprType(expr.right.get());

    // 相等比较：== / !=（借用操作数，支持聚合、Box、Vec、引用递归比较）
    if (expr.op == ast::BinaryOp::Equal || expr.op == ast::BinaryOp::NotEqual) {
        bool invert = (expr.op == ast::BinaryOp::NotEqual);
        if (semantic::isInteger(lhsTy) || semantic::isBool(lhsTy)) {
            Value *lv = emitValue(*expr.left, lhsTy);
            if (isTerminated() || lv == nullptr) {
                return nullptr;
            }
            Value *rv = emitValue(*expr.right, rhsTy);
            if (isTerminated() || rv == nullptr) {
                return nullptr;
            }
            Value *cmp = builder_.createICmp(
                invert ? ICmpPred::NE : ICmpPred::EQ, lv, rv, "cmp");
            return builder_.createZExt(cmp, builder_.i8Ty(), "cmp.b");
        }
        Value *lp = emitPlace(*expr.left);
        if (isTerminated()) {
            return nullptr;
        }
        Value *rp = emitPlace(*expr.right);
        if (isTerminated()) {
            return nullptr;
        }
        Value *eqVal = emitEqPtr(lhsTy, lp, rp);
        if (invert) {
            return builder_.createXor(eqVal, builder_.intConst(8, 1).get(),
                                      "ne");
        }
        return eqVal;
    }

    // 有序比较：< / <= / > / >=（支持多层引用解引用比较目标标量）
    if (expr.op == ast::BinaryOp::Less || expr.op == ast::BinaryOp::LessEqual ||
        expr.op == ast::BinaryOp::Greater ||
        expr.op == ast::BinaryOp::GreaterEqual) {
        Value *lv = emitValue(*expr.left, lhsTy);
        if (isTerminated() || lv == nullptr) {
            return nullptr;
        }
        Value *rv = emitValue(*expr.right, rhsTy);
        if (isTerminated() || rv == nullptr) {
            return nullptr;
        }
        semantic::TypePtr lCur = lhsTy;
        while (lCur && semantic::isReference(lCur)) {
            lCur = lCur->inner;
            lv = builder_.createLoad(irStorageType(lCur), lv, "ord.l");
        }
        semantic::TypePtr rCur = rhsTy;
        while (rCur && semantic::isReference(rCur)) {
            rCur = rCur->inner;
            rv = builder_.createLoad(irStorageType(rCur), rv, "ord.r");
        }
        bool isSigned = semantic::isSignedInteger(lCur);
        ICmpPred pred = ICmpPred::SLT;
        switch (expr.op) {
            case ast::BinaryOp::Less:
                pred = isSigned ? ICmpPred::SLT : ICmpPred::ULT;
                break;
            case ast::BinaryOp::LessEqual:
                pred = isSigned ? ICmpPred::SLE : ICmpPred::ULE;
                break;
            case ast::BinaryOp::Greater:
                pred = isSigned ? ICmpPred::SGT : ICmpPred::UGT;
                break;
            case ast::BinaryOp::GreaterEqual:
                pred = isSigned ? ICmpPred::SGE : ICmpPred::UGE;
                break;
            default:
                break;
        }
        Value *cmp = builder_.createICmp(pred, lv, rv, "ord");
        return builder_.createZExt(cmp, builder_.i8Ty(), "ord.b");
    }

    // 算术 / 位运算 / 移位（左到右求值；单层共享标量引用在运算前解引用）
    Value *lv = emitValue(*expr.left, lhsTy);
    if (isTerminated() || lv == nullptr) {
        return nullptr;
    }
    Value *rv = emitValue(*expr.right, rhsTy);
    if (isTerminated() || rv == nullptr) {
        return nullptr;
    }

    semantic::TypePtr lScalar = lhsTy;
    if (semantic::isReference(lhsTy)) {
        lScalar = lhsTy->inner;
        lv = builder_.createLoad(irStorageType(lScalar), lv, "l.deref");
    }
    if (semantic::isReference(rhsTy)) {
        rv = builder_.createLoad(irStorageType(rhsTy->inner), rv, "r.deref");
    }

    bool isSigned = semantic::isSignedInteger(lScalar);
    switch (expr.op) {
        case ast::BinaryOp::Add:
            return builder_.createAdd(lv, rv, "add");
        case ast::BinaryOp::Subtract:
            return builder_.createSub(lv, rv, "sub");
        case ast::BinaryOp::Multiply:
            return builder_.createMul(lv, rv, "mul");
        case ast::BinaryOp::Divide:
            return isSigned ? builder_.createSDiv(lv, rv, "sdiv")
                            : builder_.createUDiv(lv, rv, "udiv");
        case ast::BinaryOp::Remainder:
            return isSigned ? builder_.createSRem(lv, rv, "srem")
                            : builder_.createURem(lv, rv, "urem");
        case ast::BinaryOp::BitwiseAnd:
            return builder_.createAnd(lv, rv, "and");
        case ast::BinaryOp::BitwiseOr:
            return builder_.createOr(lv, rv, "or");
        case ast::BinaryOp::BitwiseXor:
            return builder_.createXor(lv, rv, "xor");
        case ast::BinaryOp::ShiftLeft: {
            Value *amt =
                builder_.createAnd(rv, builder_.intConst(32, 31).get(), "shamt");
            return builder_.createShl(lv, amt, "shl");
        }
        case ast::BinaryOp::ShiftRight: {
            Value *amt =
                builder_.createAnd(rv, builder_.intConst(32, 31).get(), "shamt");
            return isSigned ? builder_.createAShr(lv, amt, "ashr")
                            : builder_.createLShr(lv, amt, "lshr");
        }
        default:
            return nullptr;
    }
}

Value *IRGenerator::emitCall(const ast::CallExpr &expr, Value *dstPtr) {
    auto callIt = info_.resolvedCalls.find(&expr);
    assert(callIt != info_.resolvedCalls.end());
    const semantic::CallSignature &sig = callIt->second;

    // 聚合返回值若被忽略，分配一个临时槽位作 sret
    if (isAggregate(sig.result) && dstPtr == nullptr) {
        dstPtr = builder_.createAllocaInEntry(
            currentFn_, irStorageType(sig.result), "call.discard");
    }

    // 1. 方法调用先求 receiver place，再左到右求参，再做 receiver 解引用
    Value *recvPlacePtr = nullptr;
    semantic::TypePtr recvPlaceType;
    if (sig.isMethodCall) {
        auto *fieldAccess =
            dynamic_cast<const ast::FieldAccessExpr *>(expr.callee.get());
        assert(fieldAccess != nullptr);
        auto [p, t] = emitPlaceWithType(*fieldAccess->operand);
        if (isTerminated()) {
            return nullptr;
        }
        recvPlacePtr = p;
        recvPlaceType = t;
    }

    // 2. 左到右求值所有显式实参
    std::vector<Value *> evalArgs;
    evalArgs.reserve(expr.arguments.size());
    for (std::size_t i = 0; i < expr.arguments.size(); ++i) {
        semantic::TypePtr paramTy =
            (i < sig.params.size()) ? sig.params[i] : nullptr;
        if (isZeroSized(paramTy)) {
            emitValue(*expr.arguments[i], paramTy);
            if (isTerminated()) {
                return nullptr;
            }
            continue;
        }
        if (isAggregate(paramTy)) {
            Value *argSlot = builder_.createAllocaInEntry(
                currentFn_, irStorageType(paramTy), "arg.agg");
            emitInto(*expr.arguments[i], argSlot, paramTy);
            if (isTerminated()) {
                return nullptr;
            }
            evalArgs.push_back(argSlot);
        } else {
            Value *argVal = emitValue(*expr.arguments[i], paramTy);
            if (isTerminated()) {
                return nullptr;
            }
            evalArgs.push_back(argVal);
        }
    }

    // 3. 方法调用：将 receiver 从 recvPlaceType 剥离到 sig.selfType
    Value *selfPtr = nullptr;
    if (sig.isMethodCall) {
        selfPtr = recvPlacePtr;
        semantic::TypePtr curTy = recvPlaceType;
        while (curTy && sig.selfType && !semantic::sameType(curTy, sig.selfType)) {
            if (semantic::isReference(curTy) || semantic::isBox(curTy)) {
                selfPtr =
                    builder_.createLoad(builder_.ptrTy(), selfPtr, "self.deref");
                curTy = curTy->inner;
            } else {
                break;
            }
        }
    }

    // 4. 按调用目标派发
    switch (sig.kind) {
        case semantic::CallTargetKind::BuiltinGetI32:
            return builder_.createCall(fnGetI32_, {}, "in");
        case semantic::CallTargetKind::BuiltinPrintI32:
            builder_.createCall(fnPrintI32_, {evalArgs[0]});
            return nullptr;
        case semantic::CallTargetKind::BuiltinPrintlnI32:
            builder_.createCall(fnPrintlnI32_, {evalArgs[0]});
            return nullptr;
        case semantic::CallTargetKind::BoxNew: {
            std::uint32_t sz =
                std::max<std::uint32_t>(1, sizeOf(sig.containerElement));
            Value *heapPtr = builder_.createCall(
                fnMalloc_, {builder_.intConst(32, sz).get()}, "box.alloc");
            if (isAggregate(sig.containerElement)) {
                emitCopyBytes(heapPtr, evalArgs[0],
                              sizeOf(sig.containerElement));
            } else if (!isZeroSized(sig.containerElement)) {
                builder_.createStore(evalArgs[0], heapPtr);
            }
            return heapPtr;
        }
        case semantic::CallTargetKind::BoxClone: {
            Value *boxPtr = sig.isMethodCall ? selfPtr : evalArgs[0];
            Function *cloneFn =
                getOrCreateCloneFn(semantic::Type::makeBox(sig.containerElement));
            return builder_.createCall(cloneFn, {boxPtr}, "box.clone");
        }
        case semantic::CallTargetKind::VecNew: {
            Value *dataField = builder_.createGetElementPtr(
                vecIrType_, dstPtr,
                {builder_.intConst(32, 0).get(),
                 builder_.intConst(32, 0).get()},
                "vec.data");
            Value *lenField = builder_.createGetElementPtr(
                vecIrType_, dstPtr,
                {builder_.intConst(32, 0).get(),
                 builder_.intConst(32, 1).get()},
                "vec.len");
            Value *capField = builder_.createGetElementPtr(
                vecIrType_, dstPtr,
                {builder_.intConst(32, 0).get(),
                 builder_.intConst(32, 2).get()},
                "vec.cap");
            builder_.createStore(builder_.nullPtr().get(), dataField);
            builder_.createStore(builder_.intConst(32, 0).get(), lenField);
            builder_.createStore(builder_.intConst(32, 0).get(), capField);
            return dstPtr;
        }
        case semantic::CallTargetKind::VecLen: {
            Value *vecPtr = sig.isMethodCall ? selfPtr : evalArgs[0];
            Value *lenField = builder_.createGetElementPtr(
                vecIrType_, vecPtr,
                {builder_.intConst(32, 0).get(),
                 builder_.intConst(32, 1).get()},
                "vec.len.ptr");
            return builder_.createLoad(builder_.i32Ty(), lenField, "vec.len");
        }
        case semantic::CallTargetKind::VecIsEmpty: {
            Value *vecPtr = sig.isMethodCall ? selfPtr : evalArgs[0];
            Value *lenField = builder_.createGetElementPtr(
                vecIrType_, vecPtr,
                {builder_.intConst(32, 0).get(),
                 builder_.intConst(32, 1).get()},
                "vec.len.ptr");
            Value *len =
                builder_.createLoad(builder_.i32Ty(), lenField, "vec.len");
            Value *cmp = builder_.createICmp(
                ICmpPred::EQ, len, builder_.intConst(32, 0).get(), "empty");
            return builder_.createZExt(cmp, builder_.i8Ty(), "empty.b");
        }
        case semantic::CallTargetKind::VecPush: {
            Value *vecPtr = sig.isMethodCall ? selfPtr : evalArgs[0];
            Value *elemArg = sig.isMethodCall ? evalArgs[0] : evalArgs[1];
            Function *pushFn = getOrCreateVecPushFn(sig.containerElement);
            builder_.createCall(pushFn, {vecPtr, elemArg});
            return nullptr;
        }
        case semantic::CallTargetKind::VecRemove: {
            Value *vecPtr = sig.isMethodCall ? selfPtr : evalArgs[0];
            Value *idxArg = sig.isMethodCall ? evalArgs[0] : evalArgs[1];
            Function *remFn = getOrCreateVecRemoveFn(sig.containerElement);
            if (isAggregate(sig.containerElement)) {
                builder_.createCall(remFn, {dstPtr, vecPtr, idxArg});
                return dstPtr;
            }
            return builder_.createCall(remFn, {vecPtr, idxArg}, "removed");
        }
        case semantic::CallTargetKind::VecClone: {
            Value *vecPtr = sig.isMethodCall ? selfPtr : evalArgs[0];
            Function *cloneFn =
                getOrCreateCloneFn(semantic::Type::makeVec(sig.containerElement));
            builder_.createCall(cloneFn, {vecPtr, dstPtr});
            return dstPtr;
        }
        case semantic::CallTargetKind::ArrayLen: {
            return builder_.intConst(32, sig.selfType->length).get();
        }
        case semantic::CallTargetKind::ArrayClone: {
            Value *arrPtr = sig.isMethodCall ? selfPtr : evalArgs[0];
            Function *cloneFn = getOrCreateCloneFn(sig.selfType);
            builder_.createCall(cloneFn, {arrPtr, dstPtr});
            return dstPtr;
        }
        case semantic::CallTargetKind::ScalarOrRefClone: {
            Value *ptr = sig.isMethodCall ? selfPtr : evalArgs[0];
            return builder_.createLoad(irStorageType(sig.selfType), ptr,
                                       "clone.scalar");
        }
        case semantic::CallTargetKind::DerivedStructClone: {
            Value *stPtr = sig.isMethodCall ? selfPtr : evalArgs[0];
            Function *cloneFn = getOrCreateCloneFn(
                semantic::Type::makeStruct(sig.targetStructId));
            builder_.createCall(cloneFn, {stPtr, dstPtr});
            return dstPtr;
        }
        case semantic::CallTargetKind::UserFunction: {
            Function *callee = userFunctions_.at(sig.targetFunction);
            std::vector<Value *> callArgs;
            if (isAggregate(sig.result)) {
                callArgs.push_back(dstPtr);
            }
            if (sig.isMethodCall) {
                callArgs.push_back(selfPtr);
            }
            for (Value *arg : evalArgs) {
                callArgs.push_back(arg);
            }
            if (isAggregate(sig.result)) {
                builder_.createCall(callee, std::move(callArgs));
                return dstPtr;
            }
            if (isZeroSized(sig.result)) {
                builder_.createCall(callee, std::move(callArgs));
                return nullptr;
            }
            return builder_.createCall(callee, std::move(callArgs), "call");
        }
    }
    return nullptr;
}

void IRGenerator::emitStructExpr(const ast::StructExpr &expr, Value *dstPtr) {
    semantic::StructId structId = info_.structExprIds.at(&expr);
    const semantic::Symbol *sym = table_.lookupStruct(structId);
    assert(sym != nullptr);
    TypePtr stIrTy = irStorageType(semantic::Type::makeStruct(structId));

    // 按源码中字段书写顺序求值并写入对应偏移
    for (const ast::StructExprField &field : expr.fields) {
        std::size_t fieldIdx = 0;
        semantic::TypePtr fieldTy = nullptr;
        for (std::size_t i = 0; i < sym->fields.size(); ++i) {
            if (sym->fields[i].name == field.name) {
                fieldIdx = i;
                fieldTy = sym->fields[i].type;
                break;
            }
        }
        Value *fieldPtr = builder_.createGetElementPtr(
            stIrTy, dstPtr,
            {builder_.intConst(32, 0).get(),
             builder_.intConst(32, fieldIdx).get()},
            "init." + field.name);
        emitInto(*field.value, fieldPtr, fieldTy);
        if (isTerminated()) {
            return;
        }
    }
}

void IRGenerator::emitArrayExpr(const ast::ArrayExpr &expr, Value *dstPtr,
                                const semantic::TypePtr &targetType) {
    assert(targetType && semantic::isArray(targetType));
    semantic::TypePtr elemType = targetType->inner;
    TypePtr arrIrTy = irStorageType(targetType);

    if (expr.repeatCount.has_value()) {
        std::uint64_t count = targetType->length;
        // [elem; N]：elem 仅求值一次
        if (count == 0) {
            emitValue(*expr.elements[0], elemType);
            return;
        }
        if (isAggregate(elemType)) {
            Value *elemTmp = builder_.createAllocaInEntry(
                currentFn_, irStorageType(elemType), "rep.elem");
            emitInto(*expr.elements[0], elemTmp, elemType);
            if (isTerminated()) {
                return;
            }
            Value *idxSlot = builder_.createAllocaInEntry(
                currentFn_, builder_.i32Ty(), "rep.idx");
            builder_.createStore(builder_.intConst(32, 0).get(), idxSlot);
            BasicBlock *condBB =
                builder_.createBasicBlock(currentFn_, "rep.cond");
            BasicBlock *bodyBB =
                builder_.createBasicBlock(currentFn_, "rep.body");
            BasicBlock *doneBB =
                builder_.createBasicBlock(currentFn_, "rep.done");
            builder_.createBr(condBB);

            builder_.setInsertPoint(condBB);
            Value *cur = builder_.createLoad(builder_.i32Ty(), idxSlot, "i");
            Value *cmp = builder_.createICmp(
                ICmpPred::ULT, cur, builder_.intConst(32, count).get(), "cmp");
            builder_.createCondBr(cmp, bodyBB, doneBB);

            builder_.setInsertPoint(bodyBB);
            Value *slot = builder_.createGetElementPtr(
                arrIrTy, dstPtr, {builder_.intConst(32, 0).get(), cur}, "slot");
            emitCopyBytes(slot, elemTmp, sizeOf(elemType));
            Value *next = builder_.createAdd(
                cur, builder_.intConst(32, 1).get(), "next");
            builder_.createStore(next, idxSlot);
            builder_.createBr(condBB);

            builder_.setInsertPoint(doneBB);
            return;
        } else {
            Value *elemVal = emitValue(*expr.elements[0], elemType);
            if (isTerminated() || elemVal == nullptr) {
                return;
            }
            Value *idxSlot = builder_.createAllocaInEntry(
                currentFn_, builder_.i32Ty(), "rep.idx");
            builder_.createStore(builder_.intConst(32, 0).get(), idxSlot);
            BasicBlock *condBB =
                builder_.createBasicBlock(currentFn_, "rep.cond");
            BasicBlock *bodyBB =
                builder_.createBasicBlock(currentFn_, "rep.body");
            BasicBlock *doneBB =
                builder_.createBasicBlock(currentFn_, "rep.done");
            builder_.createBr(condBB);

            builder_.setInsertPoint(condBB);
            Value *cur = builder_.createLoad(builder_.i32Ty(), idxSlot, "i");
            Value *cmp = builder_.createICmp(
                ICmpPred::ULT, cur, builder_.intConst(32, count).get(), "cmp");
            builder_.createCondBr(cmp, bodyBB, doneBB);

            builder_.setInsertPoint(bodyBB);
            Value *slot = builder_.createGetElementPtr(
                arrIrTy, dstPtr, {builder_.intConst(32, 0).get(), cur}, "slot");
            builder_.createStore(elemVal, slot);
            Value *next = builder_.createAdd(
                cur, builder_.intConst(32, 1).get(), "next");
            builder_.createStore(next, idxSlot);
            builder_.createBr(condBB);

            builder_.setInsertPoint(doneBB);
            return;
        }
    }

    // 显式元素列表：左到右依次求值写入
    for (std::size_t i = 0; i < expr.elements.size(); ++i) {
        Value *slot = builder_.createGetElementPtr(
            arrIrTy, dstPtr,
            {builder_.intConst(32, 0).get(), builder_.intConst(32, i).get()},
            "arr.init");
        emitInto(*expr.elements[i], slot, elemType);
        if (isTerminated()) {
            return;
        }
    }
}

Value *IRGenerator::emitBlockExpr(const ast::BlockExpr &expr, Value *dstPtr,
                                  const semantic::TypePtr &targetType) {
    pushScope();
    for (const ast::StmtPtr &stmt : expr.statements) {
        if (isTerminated()) {
            break;
        }
        emitStmt(*stmt);
    }

    Value *result = nullptr;
    if (!isTerminated() && expr.tail != nullptr) {
        if (dstPtr != nullptr && isAggregate(targetType)) {
            emitInto(*expr.tail, dstPtr, targetType);
            result = dstPtr;
        } else {
            result = emitValue(*expr.tail, targetType);
        }
    }
    popScope();
    return result;
}

Value *IRGenerator::emitIfExpr(const ast::IfExpr &expr, Value *dstPtr,
                               const semantic::TypePtr &targetType) {
    Value *cond = emitValue(
        *expr.condition, semantic::Type::makeScalar(semantic::TypeKind::Bool));
    if (isTerminated() || cond == nullptr) {
        return nullptr;
    }
    Value *condI1 = builder_.createTrunc(cond, builder_.i1Ty(), "if.cond");

    bool hasValue = !isZeroSized(targetType);
    bool agg = isAggregate(targetType);
    Value *resSlot = nullptr;
    if (hasValue) {
        if (agg && dstPtr != nullptr) {
            resSlot = dstPtr;
        } else {
            resSlot = builder_.createAllocaInEntry(
                currentFn_, irStorageType(targetType), "if.res");
        }
    }

    BasicBlock *thenBB = builder_.createBasicBlock(currentFn_, "if.then");
    if (expr.elseBranch != nullptr) {
        BasicBlock *elseBB = builder_.createBasicBlock(currentFn_, "if.else");
        builder_.createCondBr(condI1, thenBB, elseBB);

        builder_.setInsertPoint(thenBB);
        if (hasValue) {
            emitInto(expr.thenBranch, resSlot, targetType);
        } else {
            emitValue(expr.thenBranch, targetType);
        }
        bool thenFalls = !isTerminated();
        BasicBlock *thenEnd = builder_.insertPoint();

        builder_.setInsertPoint(elseBB);
        if (hasValue) {
            emitInto(*expr.elseBranch, resSlot, targetType);
        } else {
            emitValue(*expr.elseBranch, targetType);
        }
        bool elseFalls = !isTerminated();
        BasicBlock *elseEnd = builder_.insertPoint();

        if (!thenFalls && !elseFalls) {
            return nullptr;
        }

        BasicBlock *mergeBB = builder_.createBasicBlock(currentFn_, "if.merge");
        if (thenFalls) {
            builder_.setInsertPoint(thenEnd);
            builder_.createBr(mergeBB);
        }
        if (elseFalls) {
            builder_.setInsertPoint(elseEnd);
            builder_.createBr(mergeBB);
        }
        builder_.setInsertPoint(mergeBB);
        if (!hasValue) {
            return nullptr;
        }
        if (agg) {
            return resSlot;
        }
        return builder_.createLoad(irStorageType(targetType), resSlot,
                                   "if.val");
    }

    BasicBlock *mergeBB = builder_.createBasicBlock(currentFn_, "if.merge");
    builder_.createCondBr(condI1, thenBB, mergeBB);

    builder_.setInsertPoint(thenBB);
    emitValue(expr.thenBranch, semantic::Type::makeUnit());
    if (!isTerminated()) {
        builder_.createBr(mergeBB);
    }

    builder_.setInsertPoint(mergeBB);
    return nullptr;
}

Value *IRGenerator::emitLoopExpr(const ast::LoopExpr &expr, Value *dstPtr,
                                 const semantic::TypePtr &targetType) {
    bool hasValue = !isZeroSized(targetType);
    bool agg = isAggregate(targetType);
    Value *resSlot = nullptr;
    if (hasValue) {
        if (agg && dstPtr != nullptr) {
            resSlot = dstPtr;
        } else {
            resSlot = builder_.createAllocaInEntry(
                currentFn_, irStorageType(targetType), "loop.res");
        }
    }

    BasicBlock *bodyBB = builder_.createBasicBlock(currentFn_, "loop.body");
    BasicBlock *exitBB = builder_.createBasicBlock(currentFn_, "loop.exit");
    builder_.createBr(bodyBB);

    loopStack_.push_back(
        LoopContext{bodyBB, exitBB, resSlot, targetType, false});

    builder_.setInsertPoint(bodyBB);
    emitValue(expr.body, semantic::Type::makeUnit());
    if (!isTerminated()) {
        builder_.createBr(bodyBB);
    }

    LoopContext ctx = loopStack_.back();
    loopStack_.pop_back();

    if (!ctx.hasBreak) {
        // 无任何 break 可达该 exit 块：移除未引用的空块并保持已终止状态
        auto &blocks = currentFn_->blocks;
        blocks.erase(std::remove_if(blocks.begin(), blocks.end(),
                                    [exitBB](const auto &blk) {
                                        return blk.get() == exitBB;
                                    }),
                     blocks.end());
        return nullptr;
    }

    builder_.setInsertPoint(exitBB);
    if (!hasValue) {
        return nullptr;
    }
    if (agg) {
        return resSlot;
    }
    return builder_.createLoad(irStorageType(targetType), resSlot, "loop.val");
}

void IRGenerator::emitWhileExpr(const ast::WhileExpr &expr) {
    BasicBlock *condBB = builder_.createBasicBlock(currentFn_, "while.cond");
    BasicBlock *bodyBB = builder_.createBasicBlock(currentFn_, "while.body");
    BasicBlock *exitBB = builder_.createBasicBlock(currentFn_, "while.exit");
    builder_.createBr(condBB);

    builder_.setInsertPoint(condBB);
    Value *cond = emitValue(
        *expr.condition, semantic::Type::makeScalar(semantic::TypeKind::Bool));
    bool condTerminated = isTerminated();
    if (!condTerminated) {
        Value *condI1 = builder_.createTrunc(cond, builder_.i1Ty(), "w.cond");
        builder_.createCondBr(condI1, bodyBB, exitBB);
    }

    loopStack_.push_back(
        LoopContext{condBB, exitBB, nullptr, semantic::Type::makeUnit(), false});

    builder_.setInsertPoint(bodyBB);
    emitValue(expr.body, semantic::Type::makeUnit());
    if (!isTerminated()) {
        builder_.createBr(condBB);
    }

    LoopContext ctx = loopStack_.back();
    loopStack_.pop_back();

    if (condTerminated && !ctx.hasBreak) {
        auto &blocks = currentFn_->blocks;
        blocks.erase(std::remove_if(blocks.begin(), blocks.end(),
                                    [exitBB](const auto &blk) {
                                        return blk.get() == exitBB;
                                    }),
                     blocks.end());
        return;
    }

    builder_.setInsertPoint(exitBB);
}

void IRGenerator::emitBreakExpr(const ast::BreakExpr &expr) {
    assert(!loopStack_.empty());
    LoopContext &ctx = loopStack_.back();
    if (expr.value != nullptr) {
        if (ctx.resultSlot != nullptr) {
            emitInto(*expr.value, ctx.resultSlot, ctx.resultType);
        } else {
            emitValue(*expr.value, semantic::Type::makeUnit());
        }
    }
    if (!isTerminated()) {
        ctx.hasBreak = true;
        builder_.createBr(ctx.breakTarget);
    }
}

void IRGenerator::emitContinueExpr(const ast::ContinueExpr &expr) {
    (void)expr;
    assert(!loopStack_.empty());
    if (!isTerminated()) {
        builder_.createBr(loopStack_.back().continueTarget);
    }
}

void IRGenerator::emitReturnExpr(const ast::ReturnExpr &expr) {
    if (expr.value != nullptr) {
        if (sretPtr_ != nullptr) {
            emitInto(*expr.value, sretPtr_, currentReturnType_);
            if (!isTerminated()) {
                builder_.createRet(nullptr);
            }
        } else if (!isZeroSized(currentReturnType_)) {
            Value *val = emitValue(*expr.value, currentReturnType_);
            if (!isTerminated()) {
                builder_.createRet(val);
            }
        } else {
            emitValue(*expr.value, currentReturnType_);
            if (!isTerminated()) {
                builder_.createRet(nullptr);
            }
        }
        return;
    }
    if (!isTerminated()) {
        builder_.createRet(nullptr);
    }
}

} // namespace rx::ir
