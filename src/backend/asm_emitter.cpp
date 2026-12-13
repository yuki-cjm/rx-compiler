#include "asm_emitter.hpp"

#include <algorithm>
#include <ostream>
#include <stdexcept>

namespace rx::backend {

AsmEmitter::AsmEmitter(std::ostream &out) : out_(out) {}

bool AsmEmitter::fitsImm12(std::int32_t value) {
    return value >= -2048 && value <= 2047;
}

void AsmEmitter::emitTextSection() { out_ << ".text\n"; }

void AsmEmitter::emitRodataSection() { out_ << ".rodata\n"; }

void AsmEmitter::emitDataSection() { out_ << ".data\n"; }

void AsmEmitter::emitBssSection() { out_ << ".bss\n"; }

void AsmEmitter::emitGlobl(const std::string &symbol) {
    out_ << ".globl " << symbol << '\n';
}

void AsmEmitter::emitAlign(unsigned powerOfTwo) {
    out_ << "  .p2align " << powerOfTwo << '\n';
}

void AsmEmitter::emitLabel(const std::string &label) { out_ << label << ":\n"; }

void AsmEmitter::emitComment(const std::string &comment) {
    out_ << "  # " << comment << '\n';
}

void AsmEmitter::emitBlankLine() { out_ << '\n'; }

void AsmEmitter::emitBytes(const std::vector<std::uint8_t> &bytes) {
    if (bytes.empty()) {
        return;
    }
    constexpr std::size_t kPerLine = 16;
    for (std::size_t i = 0; i < bytes.size(); i += kPerLine) {
        out_ << "  .byte ";
        std::size_t end = std::min(bytes.size(), i + kPerLine);
        for (std::size_t j = i; j < end; ++j) {
            if (j > i) {
                out_ << ", ";
            }
            out_ << static_cast<unsigned>(bytes[j]);
        }
        out_ << '\n';
    }
}

void AsmEmitter::emitHalf(std::uint16_t value) {
    out_ << "  .half " << value << '\n';
}

void AsmEmitter::emitWord(std::uint32_t value) {
    out_ << "  .word " << static_cast<std::int32_t>(value) << '\n';
}

void AsmEmitter::emitWordSymbol(const std::string &symbol) {
    out_ << "  .word " << symbol << '\n';
}

void AsmEmitter::emitZero(std::uint32_t count) {
    if (count == 0) {
        return;
    }
    out_ << "  .zero " << count << '\n';
}

void AsmEmitter::emitLi(const std::string &rd, std::int32_t imm) {
    if (imm == 0) {
        out_ << "  mv " << rd << ", zero\n";
    } else if (fitsImm12(imm)) {
        out_ << "  addi " << rd << ", zero, " << imm << '\n';
    } else {
        out_ << "  li " << rd << ", " << imm << '\n';
    }
}

void AsmEmitter::emitLa(const std::string &rd, const std::string &symbol) {
    out_ << "  la " << rd << ", " << symbol << '\n';
}

void AsmEmitter::emitMv(const std::string &rd, const std::string &rs) {
    if (rd == rs) {
        return;
    }
    out_ << "  mv " << rd << ", " << rs << '\n';
}

void AsmEmitter::emitAddi(const std::string &rd, const std::string &rs,
                          std::int32_t imm) {
    if (imm == 0) {
        emitMv(rd, rs);
        return;
    }
    if (fitsImm12(imm)) {
        out_ << "  addi " << rd << ", " << rs << ", " << imm << '\n';
    } else {
        emitLi("t6", imm);
        out_ << "  add " << rd << ", " << rs << ", t6\n";
    }
}

void AsmEmitter::emitLoad(const std::string &rd, const std::string &base,
                          std::int32_t offset, unsigned bytes, bool isSigned) {
    const char *op = nullptr;
    if (bytes == 1) {
        op = isSigned ? "lb" : "lbu";
    } else if (bytes == 2) {
        op = isSigned ? "lh" : "lhu";
    } else if (bytes == 4) {
        op = "lw";
    } else {
        throw std::runtime_error("unsupported load byte width in AsmEmitter");
    }

    if (fitsImm12(offset)) {
        out_ << "  " << op << ' ' << rd << ", " << offset << '(' << base
             << ")\n";
    } else {
        emitLi("t6", offset);
        out_ << "  add t6, " << base << ", t6\n";
        out_ << "  " << op << ' ' << rd << ", 0(t6)\n";
    }
}

void AsmEmitter::emitStore(const std::string &rs, const std::string &base,
                           std::int32_t offset, unsigned bytes) {
    const char *op = nullptr;
    if (bytes == 1) {
        op = "sb";
    } else if (bytes == 2) {
        op = "sh";
    } else if (bytes == 4) {
        op = "sw";
    } else {
        throw std::runtime_error("unsupported store byte width in AsmEmitter");
    }

    if (fitsImm12(offset)) {
        out_ << "  " << op << ' ' << rs << ", " << offset << '(' << base
             << ")\n";
    } else {
        emitLi("t6", offset);
        out_ << "  add t6, " << base << ", t6\n";
        out_ << "  " << op << ' ' << rs << ", 0(t6)\n";
    }
}

void AsmEmitter::emitRType(const std::string &op, const std::string &rd,
                           const std::string &rs1, const std::string &rs2) {
    out_ << "  " << op << ' ' << rd << ", " << rs1 << ", " << rs2 << '\n';
}

void AsmEmitter::emitIType(const std::string &op, const std::string &rd,
                           const std::string &rs1, std::int32_t imm) {
    out_ << "  " << op << ' ' << rd << ", " << rs1 << ", " << imm << '\n';
}

void AsmEmitter::emitUnaryPseudo(const std::string &op, const std::string &rd,
                                 const std::string &rs) {
    out_ << "  " << op << ' ' << rd << ", " << rs << '\n';
}

void AsmEmitter::emitJump(const std::string &targetLabel) {
    out_ << "  j " << targetLabel << '\n';
}

void AsmEmitter::emitLongCondBranch(const std::string &condReg,
                                    const std::string &trueLabel,
                                    const std::string &falseLabel,
                                    const std::string &skipLabel) {
    // 使用短距离反向跳转跨越无条件 j，避免条件分支目标超出 ±4KB 范围
    out_ << "  beqz " << condReg << ", " << skipLabel << '\n';
    out_ << "  j " << trueLabel << '\n';
    out_ << skipLabel << ":\n";
    out_ << "  j " << falseLabel << '\n';
}

void AsmEmitter::emitCall(const std::string &callee) {
    out_ << "  call " << callee << '\n';
}

void AsmEmitter::emitRet() { out_ << "  ret\n"; }

void AsmEmitter::emitNop() { out_ << "  nop\n"; }

} // namespace rx::backend
