#pragma once

#include "../../ast/ast.hpp"
#include "../builtin/builtin.hpp"
#include "../diag/diagnostic.hpp"
#include "../symbol/symbol_table.hpp"
#include "../type/type.hpp"

#include <optional>
#include <string>
#include <vector>

namespace rx::semantic {

enum class CallTargetKind {
    UserFunction,
    BuiltinGetI32,
    BuiltinPrintI32,
    BuiltinPrintlnI32,
    BoxNew,
    BoxClone,
    VecNew,
    VecLen,
    VecIsEmpty,
    VecPush,
    VecRemove,
    VecClone,
    ArrayLen,
    ArrayClone,
    ScalarOrRefClone,
    DerivedStructClone,
};

struct CallSignature {
    std::vector<TypePtr> params;
    TypePtr result;
    ReceiverKind receiver = ReceiverKind::None;
    TypePtr selfType;
    CallTargetKind kind = CallTargetKind::UserFunction;
    const ast::FunctionItem *targetFunction = nullptr;
    StructId targetStructId = 0;
    TypePtr containerElement;
    bool isMethodCall = false;
};

std::optional<CallSignature> resolveCallable(SymbolTable &table, Diagnostic &diag, const ast::CallExpr &call, const TypePtr &selfType);
std::optional<CallSignature> resolveMethod(SymbolTable &table, Diagnostic &diag, const TypePtr &receiverType, const std::string &methodName);

} // namespace rx::semantic
