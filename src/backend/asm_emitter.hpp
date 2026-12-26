#pragma once

#include <cstdint>
#include <iosfwd>
#include <string>
#include <vector>

namespace rx::backend {

class AsmEmitter {
  public:
    explicit AsmEmitter(std::ostream &out);

    static bool fitsImm12(std::int32_t value);

    void emitTextSection();
    void emitRodataSection();
    void emitDataSection();
    void emitBssSection();
    void emitGlobl(const std::string &symbol);
    void emitAlign(unsigned powerOfTwo);
    void emitLabel(const std::string &label);
    void emitComment(const std::string &comment);
    void emitBlankLine();

    void emitBytes(const std::vector<std::uint8_t> &bytes);
    void emitHalf(std::uint16_t value);
    void emitWord(std::uint32_t value);
    void emitWordSymbol(const std::string &symbol);
    void emitZero(std::uint32_t count);

    // t6 is reserved internally for out-of-range immediates and offsets.
    void emitLi(const std::string &rd, std::int32_t imm);
    void emitLa(const std::string &rd, const std::string &symbol);
    void emitMv(const std::string &rd, const std::string &rs);
    void emitAddi(const std::string &rd, const std::string &rs,
                  std::int32_t imm);

    void emitLoad(const std::string &rd, const std::string &base,
                  std::int32_t offset, unsigned bytes, bool isSigned = false);
    void emitStore(const std::string &rs, const std::string &base,
                   std::int32_t offset, unsigned bytes);

    void emitRType(const std::string &op, const std::string &rd,
                   const std::string &rs1, const std::string &rs2);
    void emitIType(const std::string &op, const std::string &rd,
                   const std::string &rs1, std::int32_t imm);
    void emitUnaryPseudo(const std::string &op, const std::string &rd,
                         const std::string &rs);

    void emitJump(const std::string &targetLabel);
    void emitLongCondBranch(const std::string &condReg,
                            const std::string &trueLabel,
                            const std::string &falseLabel,
                            const std::string &skipLabel);
    void emitCall(const std::string &callee);
    void emitRet();
    void emitNop();

  private:
    std::ostream &out_;
};

} // namespace rx::backend
