#pragma once

#include "../ast/ast.hpp"
#include "check/typeck.hpp"
#include "diag/diagnostic.hpp"
#include "symbol/symbol_table.hpp"

namespace rx::semantic {

// 串联所有 pass：collect -> resolve→ typeck -> consteval→ main → layout
class SemanticAnalyzer {
  public:
    bool check(const ast::Program &program);

    const Diagnostic &diagnostics() const;
    SymbolTable &table();
    const SymbolTable &table() const;
    const SemanticInfo &info() const;

  private:
    Diagnostic diag_;
    SymbolTable table_;
    SemanticInfo info_;
};

} // namespace rx::semantic
