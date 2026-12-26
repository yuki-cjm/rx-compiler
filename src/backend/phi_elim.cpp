#include "phi_elim.hpp"

#include <algorithm>

namespace rx::backend {

PhiPlan::PhiPlan(const ir::Function &function, unsigned fnIndex) {
    for (const auto &block : function.blocks) {
        const ir::BasicBlock *succ = block.get();
        for (const auto &inst : block->instructions) {
            if (inst->opcode != ir::Opcode::Phi) {
                continue;
            }
            for (const auto &entry : inst->incoming) {
                const ir::Value *val = entry.first;
                const ir::BasicBlock *pred = entry.second;
                if (!val || !pred) {
                    continue;
                }
                edgeCopies_[{pred, succ}].push_back({inst.get(), val});
            }
        }
    }

    for (const auto &entry : edgeCopies_) {
        std::uint32_t count = static_cast<std::uint32_t>(entry.second.size());
        maxEdgeCopies_ = std::max(maxEdgeCopies_, count);
    }

    // Split critical edges from CondBr predecessors into trampoline blocks.
    unsigned edgeIndex = 0;
    for (const auto &block : function.blocks) {
        const ir::BasicBlock *pred = block.get();
        if (block->instructions.empty()) {
            continue;
        }
        const ir::Instruction *term = block->instructions.back().get();
        if (term->opcode != ir::Opcode::CondBr) {
            continue;
        }
        const ir::BasicBlock *targets[2] = {term->trueTarget, term->falseTarget};
        for (const ir::BasicBlock *succ : targets) {
            if (!succ) {
                continue;
            }
            EdgeKey key{pred, succ};
            if (trampolineLabels_.find(key) != trampolineLabels_.end()) {
                continue;
            }
            auto it = edgeCopies_.find(key);
            if (it == edgeCopies_.end() || it->second.empty()) {
                continue;
            }
            std::string label = ".L_phi_" + std::to_string(fnIndex) + "_" +
                                std::to_string(edgeIndex++);
            trampolineLabels_[key] = label;
            trampolines_.push_back({std::move(label), succ, it->second});
        }
    }
}

const std::vector<PhiCopy> *
PhiPlan::edgeCopies(const ir::BasicBlock *pred,
                    const ir::BasicBlock *succ) const {
    auto it = edgeCopies_.find({pred, succ});
    if (it == edgeCopies_.end()) {
        return nullptr;
    }
    return &it->second;
}

const std::string *PhiPlan::trampolineLabel(const ir::BasicBlock *pred,
                                            const ir::BasicBlock *succ) const {
    auto it = trampolineLabels_.find({pred, succ});
    if (it == trampolineLabels_.end()) {
        return nullptr;
    }
    return &it->second;
}

} // namespace rx::backend
