#include "ir_type.hpp"

#include <utility>

namespace rx::ir {

TypePtr Type::makeVoid() {
    static const TypePtr instance = [] {
        auto type = std::make_shared<Type>();
        type->kind = TypeKind::Void;
        return type;
    }();
    return instance;
}

TypePtr Type::makeInt(unsigned bitWidth) {
    if (bitWidth == 1) {
        return makeI1();
    }
    if (bitWidth == 8) {
        return makeI8();
    }
    if (bitWidth == 32) {
        return makeI32();
    }
    auto type = std::make_shared<Type>();
    type->kind = TypeKind::Int;
    type->bitWidth = bitWidth;
    return type;
}

TypePtr Type::makePtr(TypePtr pointee) {
    auto type = std::make_shared<Type>();
    type->kind = TypeKind::Ptr;
    type->element = std::move(pointee);
    return type;
}

TypePtr Type::makeArray(TypePtr element, std::uint64_t length) {
    auto type = std::make_shared<Type>();
    type->kind = TypeKind::Array;
    type->element = std::move(element);
    type->length = length;
    return type;
}

TypePtr Type::makeStruct(std::string name, std::vector<TypePtr> fields) {
    auto type = std::make_shared<Type>();
    type->kind = TypeKind::Struct;
    type->name = std::move(name);
    type->fields = std::move(fields);
    type->isOpaque = false;
    return type;
}

TypePtr Type::makeOpaqueStruct(std::string name) {
    auto type = std::make_shared<Type>();
    type->kind = TypeKind::Struct;
    type->name = std::move(name);
    type->isOpaque = true;
    return type;
}

TypePtr Type::makeFunction(TypePtr result, std::vector<TypePtr> params) {
    auto type = std::make_shared<Type>();
    type->kind = TypeKind::Function;
    type->result = std::move(result);
    type->params = std::move(params);
    return type;
}

bool Type::isVoid() const { return kind == TypeKind::Void; }
bool Type::isInt() const { return kind == TypeKind::Int; }
bool Type::isPtr() const { return kind == TypeKind::Ptr; }
bool Type::isArray() const { return kind == TypeKind::Array; }
bool Type::isStruct() const { return kind == TypeKind::Struct; }
bool Type::isFunction() const { return kind == TypeKind::Function; }

TypePtr makeI1() {
    static const TypePtr instance = [] {
        auto type = std::make_shared<Type>();
        type->kind = TypeKind::Int;
        type->bitWidth = 1;
        return type;
    }();
    return instance;
}

TypePtr makeI8() {
    static const TypePtr instance = [] {
        auto type = std::make_shared<Type>();
        type->kind = TypeKind::Int;
        type->bitWidth = 8;
        return type;
    }();
    return instance;
}

TypePtr makeI32() {
    static const TypePtr instance = [] {
        auto type = std::make_shared<Type>();
        type->kind = TypeKind::Int;
        type->bitWidth = 32;
        return type;
    }();
    return instance;
}

} // namespace rx::ir
