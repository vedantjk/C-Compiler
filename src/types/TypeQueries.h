#pragma once

#include "StructLayout.h"
#include "types.h"

#include <memory>

namespace cc::types
{

// ---------------------------------------------------------------------------
// Target-independent type predicates and canonical size/alignment queries.
//
// Target-specific ABI rules (such as System V AMD64 eightbyte classification
// or the 16-byte standalone array alignment rule) live in src/codegen/ABI.h,
// keeping src/types/ free of backend assumptions.
// ---------------------------------------------------------------------------

// The three character types (char, signed char, unsigned char). They are integer
// types but are promoted to int before taking part in most expressions.
inline bool isCharacter(const std::shared_ptr<Type> &t)
{
    const TypeKind k = t->getKind();
    return k >= TypeKind::Char && k <= TypeKind::UChar;
}

inline bool isInteger(const std::shared_ptr<Type> &t)
{
    const TypeKind k = t->getKind();
    return k >= TypeKind::Char && k <= TypeKind::ULong;
}

inline bool isPointer(const std::shared_ptr<Type> &t) { return t->getKind() == TypeKind::Pointer; }

inline bool isArray(const std::shared_ptr<Type> &t) { return t->getKind() == TypeKind::Array; }

inline bool isStruct(const std::shared_ptr<Type> &t) { return t->getKind() == TypeKind::Struct; }

inline bool isVoid(const std::shared_ptr<Type> &t) { return t->getKind() == TypeKind::Void; }

inline bool isVoidPointer(const std::shared_ptr<Type> &t)
{
    if (t->getKind() != TypeKind::Pointer)
        return false;
    return isVoid(static_cast<const PointerType *>(t.get())->getInner());
}

inline bool isDouble(const std::shared_ptr<Type> &t) { return t->getKind() == TypeKind::Double; }

inline bool isScalar(const std::shared_ptr<Type> &t)
{
    return isInteger(t) || isPointer(t) || isDouble(t);
}

inline bool isUnsigned(const std::shared_ptr<Type> &t)
{
    const TypeKind k = t->getKind();
    return k == TypeKind::UChar || k == TypeKind::UInt || k == TypeKind::ULong;
}

// Width in bytes of a scalar integer/pointer type; 0 for non-scalars/double.
// Used for usual-arithmetic conversions, where the wider integer type wins.
inline int typeSize(const std::shared_ptr<Type> &t)
{
    switch (t->getKind())
    {
    case TypeKind::Char:
    case TypeKind::SChar:
    case TypeKind::UChar:
        return 1;
    case TypeKind::Int:
    case TypeKind::UInt:
        return 4;
    case TypeKind::Long:
    case TypeKind::ULong:
    case TypeKind::Pointer:
        return 8;
    default:
        return 0;
    }
}

// A type is complete when an object of it has a known size. void is incomplete;
// a struct is complete once its definition has been processed (a layout exists
// in `ctx` for its resolved tag); an array is complete iff it has a known extent
// and its element is (so void[3], int[], and void[3][4] are incomplete).
inline bool isComplete(const std::shared_ptr<Type> &t, const TypeContext &ctx)
{
    const TypeKind k = t->getKind();
    if (k == TypeKind::Void)
        return false;
    if (k == TypeKind::Array)
    {
        const auto *arr = static_cast<const ArrayType *>(t.get());
        return !arr->isIncomplete() && isComplete(arr->getInner(), ctx);
    }
    if (k == TypeKind::Struct)
        return ctx.findStructLayout(static_cast<const StructType *>(t.get())->getName()) != nullptr;
    return true;
}

// Byte size of any type: arrays recurse (count * element size); structs come
// from their computed layout (0 if still incomplete — callers gate on
// completeness); char kinds are 1; int/uint are 4; everything else is 8
// (long, unsigned long, double, pointer).
inline long long sizeOfType(const std::shared_ptr<Type> &t, const TypeContext &ctx)
{
    switch (t->getKind())
    {
    case TypeKind::Array:
    {
        const auto *a = static_cast<const ArrayType *>(t.get());
        return static_cast<long long>(a->getSize()) * sizeOfType(a->getInner(), ctx);
    }
    case TypeKind::Struct:
    {
        const StructLayout *l =
            ctx.findStructLayout(static_cast<const StructType *>(t.get())->getName());
        return l ? l->size : 0;
    }
    case TypeKind::Char:
    case TypeKind::SChar:
    case TypeKind::UChar:
        return 1;
    case TypeKind::Int:
    case TypeKind::UInt:
        return 4;
    default:
        return 8; // long, unsigned long, double, pointer
    }
}

// Natural type alignment — no ABI-specific standalone array promotion.
// Used for struct member layout and as the baseline alignment in TACKY.
inline int typeAlignOf(const std::shared_ptr<Type> &t, const TypeContext &ctx)
{
    switch (t->getKind())
    {
    case TypeKind::Array:
        return typeAlignOf(static_cast<const ArrayType *>(t.get())->getInner(), ctx);
    case TypeKind::Struct:
    {
        const StructLayout *l =
            ctx.findStructLayout(static_cast<const StructType *>(t.get())->getName());
        return l ? l->alignment : 1;
    }
    default:
        return static_cast<int>(sizeOfType(t, ctx));
    }
}

} // namespace cc::types
