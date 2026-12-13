#include "ir_layout.hpp"

#include <algorithm>
#include <stdexcept>

namespace rx::backend {

std::uint32_t IRLayout::alignUp(std::uint32_t value, std::uint32_t align) {
    if (align <= 1) {
        return value;
    }
    return (value + align - 1) / align * align;
}

TypeLayout IRLayout::layoutOf(const ir::TypePtr &type) const {
    if (!type) {
        return {0, 1};
    }
    switch (type->kind) {
        case ir::TypeKind::Void:
        case ir::TypeKind::Function:
            return {0, 1};
        case ir::TypeKind::Int: {
            if (type->bitWidth <= 8) {
                return {1, 1};
            }
            if (type->bitWidth <= 16) {
                return {2, 2};
            }
            if (type->bitWidth <= 32) {
                return {4, 4};
            }
            return {8, 8};
        }
        case ir::TypeKind::Ptr:
            return {4, 4};
        case ir::TypeKind::Array: {
            TypeLayout elem = layoutOf(type->element);
            std::uint64_t total =
                static_cast<std::uint64_t>(elem.size) * type->length;
            return {static_cast<std::uint32_t>(total), elem.align};
        }
        case ir::TypeKind::Struct: {
            std::uint32_t offset = 0;
            std::uint32_t maxAlign = 1;
            for (const ir::TypePtr &field : type->fields) {
                TypeLayout fl = layoutOf(field);
                offset = alignUp(offset, fl.align);
                offset += fl.size;
                maxAlign = std::max(maxAlign, fl.align);
            }
            return {alignUp(offset, maxAlign), maxAlign};
        }
    }
    return {0, 1};
}

std::uint32_t IRLayout::sizeOf(const ir::TypePtr &type) const {
    return layoutOf(type).size;
}

std::uint32_t IRLayout::alignOf(const ir::TypePtr &type) const {
    return layoutOf(type).align;
}

std::uint32_t IRLayout::fieldOffset(const ir::TypePtr &structType,
                                    std::size_t fieldIndex) const {
    if (!structType || structType->kind != ir::TypeKind::Struct) {
        throw std::runtime_error("fieldOffset called on non-struct IR type");
    }
    if (fieldIndex >= structType->fields.size()) {
        throw std::runtime_error("struct field index out of range");
    }
    std::uint32_t offset = 0;
    for (std::size_t i = 0; i <= fieldIndex; ++i) {
        TypeLayout fl = layoutOf(structType->fields[i]);
        offset = alignUp(offset, fl.align);
        if (i == fieldIndex) {
            return offset;
        }
        offset += fl.size;
    }
    return offset;
}

} // namespace rx::backend
