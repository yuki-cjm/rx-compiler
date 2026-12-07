#pragma once

#include "../ast/ast.hpp"
#include "../semantic/semantic.hpp"
#include "ir_builder.hpp"
#include "ir_value.hpp"

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace rx::ir {

// 将经过语义分析的 AST lowering 为 RV32IM / ILP32 LLVM IR Module。
class IRGenerator {
  public:
    IRGenerator(semantic::SymbolTable &table,
                const semantic::SemanticInfo &info);

    Module generate(const ast::Program &program);

  private:
    struct LayoutInfo {
        std::uint32_t size = 0;
        std::uint32_t align = 1;
    };

    struct LocalVar {
        Value *allocaPtr = nullptr;
        semantic::TypePtr type;
    };

    struct LoopContext {
        BasicBlock *continueTarget = nullptr;
        BasicBlock *breakTarget = nullptr;
        Value *resultSlot = nullptr;
        semantic::TypePtr resultType;
        bool hasBreak = false;
    };

    // ---- 类型与布局 ----
    static bool isAggregate(const semantic::TypePtr &type);
    static bool isZeroSized(const semantic::TypePtr &type);
    TypePtr irStorageType(const semantic::TypePtr &type);
    LayoutInfo layoutOf(const semantic::TypePtr &type);
    std::uint32_t sizeOf(const semantic::TypePtr &type);
    std::uint32_t alignOf(const semantic::TypePtr &type);
    std::string typeKey(const semantic::TypePtr &type) const;

    // ---- 运行时与辅助函数 ----
    void declareRuntimeFunctions();
    void defineBuiltinIOFunctions();
    void defineMainWrapper(Function *sourceMain);
    void emitCopyBytes(Value *dstPtr, Value *srcPtr, std::uint32_t bytes);
    void emitCopyBytesDynamic(Value *dstPtr, Value *srcPtr, Value *bytes);

    Function *getOrCreateCloneFn(const semantic::TypePtr &type);
    void emitCloneInto(const semantic::TypePtr &type, Value *srcPtr,
                       Value *dstPtr);

    Function *getOrCreateEqFn(const semantic::TypePtr &type);
    Value *emitEqPtr(const semantic::TypePtr &type, Value *lhsPtr,
                     Value *rhsPtr);

    Function *getOrCreateVecPushFn(const semantic::TypePtr &elemType);
    Function *getOrCreateVecRemoveFn(const semantic::TypePtr &elemType);

    // ---- 函数声明与定义 ----
    std::string mangleFunction(const ast::FunctionItem &fn,
                               semantic::StructId implStructId) const;
    Function *declareUserFunction(const ast::FunctionItem &fn,
                                  semantic::StructId implStructId);
    void emitFunctionBody(const ast::FunctionItem &fn,
                          semantic::StructId implStructId);

    // ---- 作用域与控制流工具 ----
    void pushScope();
    void popScope();
    void bindLocal(const std::string &name, Value *allocaPtr,
                   semantic::TypePtr type);
    const LocalVar *lookupLocal(const std::string &name) const;
    bool isTerminated() const;
    Value *coerceValue(Value *val, const semantic::TypePtr &from,
                       const semantic::TypePtr &to);
    bool isPlaceExpr(const ast::Expr &expr) const;

    // ---- 语句与表达式 lowering ----
    void emitStmt(const ast::Stmt &stmt);
    void emitLetStmt(const ast::LetStmt &stmt);

    Value *emitValue(const ast::Expr &expr,
                     const semantic::TypePtr &expectedType = nullptr);
    void emitInto(const ast::Expr &expr, Value *dstPtr,
                  const semantic::TypePtr &expectedType);
    Value *emitPlace(const ast::Expr &expr);
    std::pair<Value *, semantic::TypePtr>
    emitPlaceWithType(const ast::Expr &expr);

    Value *emitLiteralInt(const ast::IntegerLiteralExpr &expr);
    Value *emitPathValue(const ast::PathInExpr &expr);
    Value *emitUnary(const ast::UnaryExpr &expr);
    Value *emitCast(const ast::CastExpr &expr);
    Value *emitBinary(const ast::BinaryExpr &expr);
    Value *emitShortCircuit(const ast::BinaryExpr &expr);
    Value *emitAssignment(const ast::BinaryExpr &expr);
    Value *emitCompoundAssignment(const ast::BinaryExpr &expr);
    Value *emitCall(const ast::CallExpr &expr, Value *dstPtr);
    void emitStructExpr(const ast::StructExpr &expr, Value *dstPtr);
    void emitArrayExpr(const ast::ArrayExpr &expr, Value *dstPtr,
                       const semantic::TypePtr &targetType);
    Value *emitBlockExpr(const ast::BlockExpr &expr, Value *dstPtr,
                         const semantic::TypePtr &targetType);
    Value *emitIfExpr(const ast::IfExpr &expr, Value *dstPtr,
                      const semantic::TypePtr &targetType);
    Value *emitLoopExpr(const ast::LoopExpr &expr, Value *dstPtr,
                        const semantic::TypePtr &targetType);
    void emitWhileExpr(const ast::WhileExpr &expr);
    void emitBreakExpr(const ast::BreakExpr &expr);
    void emitContinueExpr(const ast::ContinueExpr &expr);
    void emitReturnExpr(const ast::ReturnExpr &expr);

    semantic::SymbolTable &table_;
    const semantic::SemanticInfo &info_;

    Module module_;
    IRBuilder builder_;

    // 运行时 libc 外部声明
    Function *fnPrintf_ = nullptr;
    Function *fnScanf_ = nullptr;
    Function *fnMalloc_ = nullptr;
    Function *fnMemcpy_ = nullptr;
    Function *fnMemmove_ = nullptr;

    // 内建 I/O 包装函数
    Function *fnGetI32_ = nullptr;
    Function *fnPrintI32_ = nullptr;
    Function *fnPrintlnI32_ = nullptr;

    // 共享 Vec 结构体类型：%struct.__rx_vec = { ptr, i32, i32 }
    TypePtr vecIrType_;

    // 缓存
    std::unordered_map<semantic::StructId, TypePtr> structIrTypes_;
    std::unordered_map<semantic::StructId, LayoutInfo> structLayouts_;
    std::unordered_map<const ast::FunctionItem *, Function *> userFunctions_;
    std::unordered_map<std::string, Function *> cloneFnCache_;
    std::unordered_map<std::string, Function *> eqFnCache_;
    std::unordered_map<std::string, Function *> vecPushCache_;
    std::unordered_map<std::string, Function *> vecRemoveCache_;

    // 当前函数上下文
    Function *currentFn_ = nullptr;
    semantic::TypePtr currentReturnType_;
    semantic::TypePtr currentSelfType_;
    Value *sretPtr_ = nullptr;
    std::vector<std::unordered_map<std::string, LocalVar>> scopes_;
    std::vector<LoopContext> loopStack_;
};

} // namespace rx::ir
