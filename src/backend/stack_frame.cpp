#include "stack_frame.hpp"

#include <algorithm>
#include <stdexcept>

namespace rx::backend {

StackFrame::StackFrame(const ir::Function &function, const IRLayout &layout) {
    // 预留 saved ra (-4) 和 saved s0 (-8)
    std::uint32_t usedBytes = 8;
    std::uint32_t maxOutgoingStackArgs = 0;

    // 为函数内所有 alloca 分配局部存储槽，同时统计最大栈传参个数
    for (const auto &block : function.blocks) {
        for (const auto &inst : block->instructions) {
            if (inst->opcode == ir::Opcode::Alloca) {
                TypeLayout tl = layout.layoutOf(inst->sourceType);
                std::uint32_t size = std::max<std::uint32_t>(1, tl.size);
                std::uint32_t align = std::max<std::uint32_t>(1, tl.align);
                // s0 是 16 字节对齐的；只要向下分配后的 usedBytes 对齐到 align，
                // s0 - usedBytes 即满足 align 对齐要求。
                usedBytes = IRLayout::alignUp(usedBytes + size, align);
                allocaOffsets_[inst.get()] = -static_cast<std::int32_t>(usedBytes);
            } else if (inst->opcode == ir::Opcode::Call) {
                if (inst->operands.size() > 8) {
                    std::uint32_t stackArgs =
                        static_cast<std::uint32_t>(inst->operands.size() - 8);
                    maxOutgoingStackArgs =
                        std::max(maxOutgoingStackArgs, stackArgs);
                }
            }
        }
    }

    // 形参位置：前 8 个（a0..a7）落入栈帧槽位，第 9+ 个直接从 caller 栈帧读取
    for (const auto &arg : function.arguments) {
        if (arg->index < 8) {
            usedBytes = IRLayout::alignUp(usedBytes, 4) + 4;
            valueOffsets_[arg.get()] = -static_cast<std::int32_t>(usedBytes);
        } else {
            std::int32_t incomingOffset =
                static_cast<std::int32_t>((arg->index - 8) * 4);
            valueOffsets_[arg.get()] = incomingOffset;
        }
    }

    // 所有产生标量结果的非 alloca 指令分配 4 字节 SSA 溢出槽
    for (const auto &block : function.blocks) {
        for (const auto &inst : block->instructions) {
            if (inst->opcode == ir::Opcode::Alloca) {
                continue;
            }
            if (inst->type && !inst->type->isVoid()) {
                usedBytes = IRLayout::alignUp(usedBytes, 4) + 4;
                valueOffsets_[inst.get()] = -static_cast<std::int32_t>(usedBytes);
            }
        }
    }

    std::uint32_t outgoingBytes = maxOutgoingStackArgs * 4;
    frameSize_ = IRLayout::alignUp(usedBytes + outgoingBytes, 16);
}

bool StackFrame::hasAllocaSlot(const ir::Value *value) const {
    return allocaOffsets_.find(value) != allocaOffsets_.end();
}

std::int32_t StackFrame::allocaOffset(const ir::Value *value) const {
    auto it = allocaOffsets_.find(value);
    if (it == allocaOffsets_.end()) {
        throw std::runtime_error("missing alloca slot in StackFrame");
    }
    return it->second;
}

bool StackFrame::hasValueSlot(const ir::Value *value) const {
    return valueOffsets_.find(value) != valueOffsets_.end();
}

std::int32_t StackFrame::valueOffset(const ir::Value *value) const {
    auto it = valueOffsets_.find(value);
    if (it == valueOffsets_.end()) {
        throw std::runtime_error("missing value slot in StackFrame");
    }
    return it->second;
}

} // namespace rx::backend
