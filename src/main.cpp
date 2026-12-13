#include "Lexer.h"
#include "Parser.h"
#include "antlr4-runtime.h"
#include "ast/ast_builder.hpp"
#include "ast/ast_printer.hpp"
#include "backend/codegen.hpp"
#include "ir/ir_gen.hpp"
#include "semantic/semantic.hpp"

#include <fstream>
#include <iostream>
#include <memory>

namespace {

class ErrorCounter final : public antlr4::BaseErrorListener {
  public:
    void syntaxError(antlr4::Recognizer *, antlr4::Token *, size_t, size_t,
                     const std::string &message, std::exception_ptr) override {
        ++count;
        std::cerr << "syntax error: " << message << '\n';
    }

    size_t count = 0;
};

} // namespace

int main(int argc, char **argv) {
    bool printAst = false;
    bool semantic = false;
    bool emitIr = false;
    bool emitCodegen = false;
    const char *sourcePath = nullptr;
    const char *outputPath = nullptr;
    const char *usage =
        "usage: rx-parse [--ast] [--semantic] [--ir] [--codegen] [-o output] [source.rx]\n";
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--ast") {
            printAst = true;
        } else if (argument == "--semantic") {
            semantic = true;
        } else if (argument == "--ir") {
            emitIr = true;
        } else if (argument == "--codegen") {
            emitCodegen = true;
        } else if (argument == "-o") {
            if (i + 1 >= argc) {
                std::cerr << "missing argument for -o\n" << usage;
                return 2;
            }
            outputPath = argv[++i];
        } else if (argument == "--help") {
            std::cout << usage;
            return 0;
        } else if (!argument.empty() && argument.front() == '-') {
            std::cerr << "unknown option: " << argument << '\n' << usage;
            return 2;
        } else if (sourcePath == nullptr) {
            sourcePath = argv[i];
        } else {
            std::cerr << "only one source file may be specified\n" << usage;
            return 2;
        }
    }

    std::unique_ptr<std::istream> file;
    std::istream *source = &std::cin;
    if (sourcePath != nullptr) {
        auto input =
            std::make_unique<std::ifstream>(sourcePath, std::ios::binary);
        if (!*input) {
            std::cerr << "cannot open source file: " << sourcePath << '\n';
            return 2;
        }
        source = input.get();
        file = std::move(input);
    }

    antlr4::ANTLRInputStream input(*source);
    rx::Lexer lexer(&input);
    ErrorCounter errors;
    lexer.removeErrorListeners();
    lexer.addErrorListener(&errors);

    antlr4::CommonTokenStream tokens(&lexer);
    rx::Parser parser(&tokens);
    parser.removeErrorListeners();
    parser.addErrorListener(&errors);

    auto *tree = parser.crate();
    if (errors.count != 0) {
        return 1;
    }

    if (semantic || emitIr || emitCodegen) {
        try {
            rx::ast::Program program = rx::ast::AstBuilder().build(tree);
            rx::semantic::SemanticAnalyzer analyzer;
            bool ok = analyzer.check(program);
            for (const std::string &message :
                 analyzer.diagnostics().messages()) {
                std::cerr << "error: " << message << '\n';
            }
            if (!ok) {
                return 1;
            }
            if (!emitIr && !emitCodegen) {
                return 0;
            }

            rx::ir::IRGenerator generator(analyzer.table(), analyzer.info());
            rx::ir::Module module = generator.generate(program);

            auto writeOutput = [&](std::ostream &out) {
                if (emitCodegen) {
                    rx::backend::RV32Codegen codegen;
                    codegen.emitModule(module, out);
                } else {
                    module.print(out);
                }
            };

            if (outputPath != nullptr) {
                std::ofstream out(outputPath, std::ios::binary);
                if (!out) {
                    std::cerr << "cannot open output file: " << outputPath
                              << '\n';
                    return 2;
                }
                writeOutput(out);
            } else {
                writeOutput(std::cout);
            }
            return 0;
        } catch (const std::runtime_error &error) {
            std::cerr << "compilation error: " << error.what() << '\n';
            return 1;
        }
    }

    if (!printAst) {
        std::cout << tree->toStringTree(&parser) << '\n';
        return 0;
    }

    try {
        rx::ast::Program program = rx::ast::AstBuilder().build(tree);
        rx::ast::ASTPrinter printer(std::cout);
        printer.printProgram(program);
    } catch (const std::runtime_error &error) {
        std::cerr << "AST lowering error: " << error.what() << '\n';
        return 1;
    }
    return 0;
}
