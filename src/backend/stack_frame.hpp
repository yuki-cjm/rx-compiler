#pragma once

#include "../ir/ir_value.hpp"
#include "ir_layout.hpp"

#include <cstdint>
#include <unordered_map>

namespace rx::backend {

// 单个函数的 RV32IM 栈帧布局（以 s0/fp 指向进入函数时的 sp 为基准）：
//   高地址  [s0 + 0], [s0 + 4], ...   第 9+ 个形参（由调用者准备）
//   s0 -->  -------------------------
//           [s0 - 4]                  saved ra
//           [s0 - 8]                  saved s0
//           [s0 - ...]                alloca 局部存储区（按类型对齐）
//           [s0 - ...]                形参 0..7 与 SSA 值溢出槽（4 字节对齐）
//           [sp + 0], [sp + 4], ...   outgoing stack args（调用 >8 参函数时）
//   sp -->  ------------------------- (保证 16 字节对齐)
class StackFrame {
  public:
    StackFrame() = default;
    StackFrame(const ir::Function &function, const IRLayout &layout);

    std::uint32_t frameSize() const { return frameSize_; }
    std::int32_t raOffset() const { return -4; }
    std::int32_t s0Offset() const { return -8; }

    bool hasAllocaSlot(const ir::Value *value) const;
    std::int32_t allocaOffset(const ir::Value *value) const;

    bool hasValueSlot(const ir::Value *value) const;
    std::int32_t valueOffset(const ir::Value *value) const;

  private:
    std::uint32_t frameSize_ = 16;
    std::unordered_map<const ir::Value *, std::int32_t> allocaOffsets_;
    std::unordered_map<const ir::Value *, std::int32_t> valueOffsets_;
};

} // namespace rx::backend
