#pragma once

#include "../ir/ir_type.hpp"

#include <cstddef>
#include <cstdint>

namespace rx::backend {

struct TypeLayout {
    std::uint32_t size = 0;
    std::uint32_t align = 1;
};

class IRLayout {
  public:
    static std::uint32_t alignUp(std::uint32_t value, std::uint32_t align);

    TypeLayout layoutOf(const ir::TypePtr &type) const;
    std::uint32_t sizeOf(const ir::TypePtr &type) const;
    std::uint32_t alignOf(const ir::TypePtr &type) const;
    std::uint32_t fieldOffset(const ir::TypePtr &structType,
                              std::size_t fieldIndex) const;
};

} // namespace rx::backend
