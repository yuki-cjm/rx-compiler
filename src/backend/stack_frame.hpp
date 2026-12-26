#pragma once

#include "../ir/ir_value.hpp"
#include "ir_layout.hpp"

#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace rx::backend {

// Frame layout relative to s0 (caller sp): saved ra/s0, allocas, SSA slots, phi temps, outgoing args.
class StackFrame {
  public:
    StackFrame() = default;
    StackFrame(const ir::Function &function, const IRLayout &layout,
               std::uint32_t phiTempCount = 0);

    std::uint32_t frameSize() const { return frameSize_; }
    std::int32_t raOffset() const { return -4; }
    std::int32_t s0Offset() const { return -8; }

    bool hasAllocaSlot(const ir::Value *value) const;
    std::int32_t allocaOffset(const ir::Value *value) const;

    bool hasValueSlot(const ir::Value *value) const;
    std::int32_t valueOffset(const ir::Value *value) const;

    std::int32_t phiTempOffset(std::size_t index) const;

  private:
    std::uint32_t frameSize_ = 16;
    std::unordered_map<const ir::Value *, std::int32_t> allocaOffsets_;
    std::unordered_map<const ir::Value *, std::int32_t> valueOffsets_;
    std::vector<std::int32_t> phiTempOffsets_;
};

} // namespace rx::backend
