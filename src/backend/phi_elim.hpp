#pragma once

#include "../ir/ir_value.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace rx::backend {

struct PhiCopy {
    const ir::Instruction *phi = nullptr;
    const ir::Value *incoming = nullptr;
};

struct PhiTrampoline {
    std::string label;
    const ir::BasicBlock *target = nullptr;
    std::vector<PhiCopy> copies;
};

class PhiPlan {
  public:
    PhiPlan() = default;
    PhiPlan(const ir::Function &function, unsigned fnIndex);

    std::uint32_t maxEdgeCopies() const { return maxEdgeCopies_; }

    const std::vector<PhiCopy> *
    edgeCopies(const ir::BasicBlock *pred, const ir::BasicBlock *succ) const;

    const std::string *trampolineLabel(const ir::BasicBlock *pred,
                                       const ir::BasicBlock *succ) const;

    const std::vector<PhiTrampoline> &trampolines() const {
        return trampolines_;
    }

  private:
    using EdgeKey = std::pair<const ir::BasicBlock *, const ir::BasicBlock *>;

    std::uint32_t maxEdgeCopies_ = 0;
    std::map<EdgeKey, std::vector<PhiCopy>> edgeCopies_;
    std::map<EdgeKey, std::string> trampolineLabels_;
    std::vector<PhiTrampoline> trampolines_;
};

} // namespace rx::backend
