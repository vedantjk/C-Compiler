#include "SemanticAnalyzer.h"

namespace cc::sema
{
using namespace cc::types;
using namespace cc::ast;
using namespace cc::diag;

// ------------------------------------------------------------------ //
// Initializer normalization (C89 3.5.7 brace elision).
//
// A braced list is normalized against its target type into a canonical
// nested InitExpr that mirrors the target, so the rest of the pipeline
// (static image builder, TACKY emitInitializer) can walk it without
// knowing about elided braces or redundant `{"str"}` wrappers. The
// normalization is built from three pieces:
//   consumeSubobject           consumes one element as one sub-object,
//   consumeAggregateFromCursor fills an aggregate from a flat cursor,
//   normalizeBraced            entry point for one braced list.
// ------------------------------------------------------------------ //
// Consume elements[idx] as one sub-object of type subT, advancing `idx`
// past everything the sub-object's initializer covers. `out` receives the
// (possibly rewrapped) initializer expression for the sub-object. Returns
// false after reporting a bad element.
bool SemanticAnalyzer::consumeSubobject(const std::shared_ptr<Type> &subT,
                                        std::vector<std::unique_ptr<Expression>> &elements,
                                        size_t &idx, int line, int col,
                                        std::unique_ptr<Expression> &out)
{
    // Inspect the element BEFORE moving anything: moving it first would
    // leave elements[idx] null when brace elision recurses into the same
    // slot.
    Expression *direct = elements[idx].get();

    if (auto *sub = dyn_cast<InitExpr>(direct))
    {
        // char s[] = {"hi"}: a lone string literal in redundant braces
        // fills a 1D char array — strip the braces.
        if (const auto arr = dyn_pointer_cast<ArrayType>(subT))
        {
            if (isCharacter(arr->getInner()) && sub->elements.size() == 1 &&
                isa<StringLiterals>(sub->elements[0].get()))
            {
                out = std::move(sub->elements[0]);
                ++idx;
                return true;
            }
        }
        // A braced sub-initializer: recursively normalize its own elements
        // against the sub-object type (its braces are its only elements).
        std::unique_ptr<Expression> taken = std::move(elements[idx++]);
        auto *subList = cast<InitExpr>(taken.get());
        auto subOut =
            normalizeBraced(subT, subList->elements, subList->getLine(), subList->getCol());
        if (!subOut)
            return false;
        out = std::move(subOut);
        return true;
    }

    if (const auto arr = dyn_pointer_cast<ArrayType>(subT))
    {
        // A string literal fills a 1D character array whole (plain or
        // braced; braces were stripped above).
        if (isCharacter(arr->getInner()) && isa<StringLiterals>(direct))
        {
            out = std::move(elements[idx++]);
            return true;
        }
        // Brace elision into a sub-array: consume flat elements from the
        // same outer list until the sub-array is full. An incomplete
        // element type has no extent to fill.
        if (arr->isIncomplete())
        {
            error(line, col,
                  "cannot initialize array type " + subT->toString() +
                      " with a scalar initializer.");
            return false;
        }
        auto norm =
            consumeAggregateFromCursor(subT, elements, idx, direct->getLine(), direct->getCol());
        if (!norm)
            return false;
        out = std::move(norm);
        return true;
    }

    if (structLayoutOf(subT))
    {
        // A struct-typed expression fills a struct sub-object whole.
        if (direct->resolvedType && direct->resolvedType->equals(*subT))
        {
            out = std::move(elements[idx++]);
            return true;
        }
        // Brace elision: the struct's members come from the flat list.
        auto norm =
            consumeAggregateFromCursor(subT, elements, idx, direct->getLine(), direct->getCol());
        if (!norm)
            return false;
        out = std::move(norm);
        return true;
    }

    // Scalar sub-object — including a pointer initialized by a string
    // literal (decayArray + convertByAssignment/isAssignmentCompatible in
    // checkInitializer handle `char *` vs `signed char *` there). Consume
    // exactly this element.
    out = std::move(elements[idx++]);
    return true;
}

// Fill the aggregate `aggT` from `elements` starting at cursor `idx`,
// advancing it. A complete array consumes up to its length, an incomplete
// array consumes whatever remains, a struct consumes its members. Returns
// the canonical nested InitExpr (null after reporting an error).
std::unique_ptr<Expression>
SemanticAnalyzer::consumeAggregateFromCursor(const std::shared_ptr<Type> &aggT,
                                             std::vector<std::unique_ptr<Expression>> &elements,
                                             size_t &idx, int line, int col)
{
    auto arr = dyn_pointer_cast<ArrayType>(aggT);
    const StructLayout *layout = arr ? nullptr : structLayoutOf(aggT);
    const bool unbounded = arr && arr->isIncomplete();
    const size_t limit = unbounded ? 0 : arr ? arr->getSize() : layout->members.size();
    size_t pos = 0; // sub-object position within this aggregate
    std::vector<std::unique_ptr<Expression>> filled;
    while (idx < elements.size() && (unbounded || pos < limit))
    {
        const std::shared_ptr<Type> subT = arr ? arr->getInner() : layout->members[pos].type;
        std::unique_ptr<Expression> sub;
        if (!consumeSubobject(subT, elements, idx, line, col, sub))
            return nullptr;
        filled.push_back(std::move(sub));
        ++pos;
    }
    auto norm = std::make_unique<InitExpr>(std::move(filled), line, col);
    norm->resolvedType = aggT;
    return norm;
}

// Normalize a braced list (already split into `elements`) against the
// target type, applying C89 3.5.7 brace-elision rules. Returns the
// canonical nested InitExpr for an aggregate target, the unwrapped element
// for a single-element list wrapping a scalar, or the string literal
// itself for `{"str"}` against a 1D char array. Null after reporting.
std::unique_ptr<Expression>
SemanticAnalyzer::normalizeBraced(const std::shared_ptr<Type> &targetType,
                                  std::vector<std::unique_ptr<Expression>> &elements, int line,
                                  int col)
{
    // char s[4] = {"hi"}: a single string literal fills a 1D char array
    // whole — return the string itself.
    if (const auto arr = dyn_pointer_cast<ArrayType>(targetType))
    {
        if (isCharacter(arr->getInner()) && elements.size() == 1 &&
            isa<StringLiterals>(elements[0].get()))
            return std::move(elements[0]);
    }

    // A scalar target holds exactly one element (C89 allows `int x = {1};`).
    if (!isArray(targetType) && !structLayoutOf(targetType))
    {
        if (elements.size() != 1)
        {
            error(line, col,
                  "compound initializer cannot initialize scalar type " + targetType->toString() +
                      ".");
            return nullptr;
        }
        if (isa<InitExpr>(elements[0].get()))
        {
            error(line, col,
                  "compound initializer cannot initialize scalar type " + targetType->toString() +
                      ".");
            return nullptr;
        }
        return std::move(elements[0]);
    }

    // Aggregate: walk the sub-objects with a cursor over the flat list;
    // anything left over belongs to no sub-object.
    size_t idx = 0;
    auto norm = consumeAggregateFromCursor(targetType, elements, idx, line, col);
    if (!norm)
        return nullptr;
    if (idx < elements.size())
    {
        error(line, col, "too many elements in initializer for " + targetType->toString() + ".");
        return nullptr;
    }
    return norm;
}

// Check an initializer against its target type. A braced list is first
// normalized against the target (brace-elision rules, C89 3.5.7) into a
// canonical nested InitExpr mirroring the target; each child is then
// recursively checked against its (sub-)object type. Leaf expressions are
// decayed/converted to their (sub-)object type. Static initializers are
// validated but not materialized (their constants are folded separately
// for the data section). `alreadyNormalized` marks an initializer that was
// already normalized against this target by deduceUnsizedArrayInit.
void SemanticAnalyzer::checkInitializer(const std::shared_ptr<Type> &targetType,
                                        std::unique_ptr<Expression> &init, bool isStatic, int line,
                                        int col, bool alreadyNormalized)
{
    // The outermost aggregate initializer must be a braced list (or a
    // string literal for a 1D char array; a struct-typed expression for a
    // non-static struct, handled below). Normalize brace-elided lists into
    // the canonical nested shape so the rest of the pipeline walks them
    // unchanged.
    if (!alreadyNormalized)
    {
        if (auto *initList = dyn_cast<InitExpr>(init.get()))
        {
            auto norm = normalizeBraced(targetType, initList->elements, line, col);
            if (!norm)
                return;
            init = std::move(norm);
        }
    }

    if (auto *initList = dyn_cast<InitExpr>(init.get()))
    {
        if (const auto layout = structLayoutOf(targetType))
        {
            // Bind each initializer to the corresponding member; a short
            // list leaves the trailing members zero-initialized.
            if (initList->elements.size() > layout->members.size())
            {
                error(line, col,
                      "too many elements in initializer for " + targetType->toString() + ".");
                return;
            }
            for (size_t i = 0; i < initList->elements.size(); ++i)
                checkInitializer(layout->members[i].type, initList->elements[i], isStatic, line,
                                 col, true);
            initList->resolvedType = targetType;
            return;
        }
        if (const auto arr = dyn_pointer_cast<ArrayType>(targetType))
        {
            if (initList->elements.size() > arr->getSize())
            {
                error(line, col,
                      "too many elements in initializer for " + targetType->toString() + ".");
                return;
            }
            for (auto &element : initList->elements)
                checkInitializer(arr->getInner(), element, isStatic, line, col, true);
            initList->resolvedType = targetType;
            return;
        }
        error(line, col,
              "compound initializer cannot initialize scalar type " + targetType->toString() + ".");
        return;
    }

    // A single scalar initializer for this (sub-)object.
    if (const auto arr = dyn_pointer_cast<ArrayType>(targetType))
    {
        // The only non-brace initializer an array accepts is a string
        // literal initializing a character array.
        const auto *strLit = dyn_cast<StringLiterals>(init.get());
        if (strLit && isCharacter(arr->getInner()))
        {
            // init->resolvedType is char[chars+1] (counting the null). The
            // null may be dropped on an exact fit, so it's the character
            // count that must not exceed the array length.
            const auto strArr = dyn_pointer_cast<ArrayType>(init->resolvedType);
            if (strArr && strArr->getSize() - 1 > arr->getSize())
                error(line, col, "string literal too long for " + targetType->toString() + ".");
            return;
        }
        if (strLit)
        {
            error(line, col,
                  "string literal cannot initialize non-character array " + targetType->toString() +
                      ".");
            return;
        }
        error(line, col,
              "cannot initialize array type " + targetType->toString() +
                  " with a scalar initializer.");
        return;
    }

    init = decayArray(std::move(init));
    if (isStatic)
    {
        // Conversions aren't materialized for static initializers; the
        // constant was folded by the caller. Just validate assignability.
        if (!isAssignmentCompatible(targetType, init.get()))
            error(line, col,
                  "cannot initialize " + targetType->toString() + " with " +
                      init->resolvedType->toString() + ".");
    }
    else
    {
        init = convertByAssignment(std::move(init), targetType, line, col);
    }
}

// Fold a constant static initializer into its flat data image. Brace lists
// recurse into element offsets and append a trailing Zero for any uninitialized
// tail; scalar leaves are converted to the (sub-)object type.
void SemanticAnalyzer::buildStaticInits(const std::shared_ptr<Type> &targetType,
                                        const Expression *init, std::vector<StaticInit> &out)
{
    if (!init)
        return;
    if (const auto *initList = dyn_cast<InitExpr>(init))
    {
        if (const auto arr = dyn_pointer_cast<ArrayType>(targetType))
        {
            const auto elem = arr->getInner();
            const size_t count = std::min(initList->elements.size(), arr->getSize());
            for (size_t i = 0; i < count; ++i)
                buildStaticInits(elem, initList->elements[i].get(), out);
            const long long pad =
                static_cast<long long>(arr->getSize() - count) * sizeOfType(elem);
            if (pad > 0)
                out.push_back(StaticInit::zero(pad));
            return;
        }
        const auto layout = structLayoutOf(targetType);
        if (!layout)
            return;
        // Walk members in offset order, emitting zero padding for the gaps
        // between members and for any uninitialized trailing members.
        long long cur = 0;
        const size_t count = std::min(initList->elements.size(), layout->members.size());
        for (size_t i = 0; i < count; ++i)
        {
            const auto &m = layout->members[i];
            if (m.offset > cur)
                out.push_back(StaticInit::zero(m.offset - cur));
            buildStaticInits(m.type, initList->elements[i].get(), out);
            cur = m.offset + sizeOfType(m.type);
        }
        if (layout->size > cur)
            out.push_back(StaticInit::zero(layout->size - cur));
        return;
    }

    // A string literal initializing a character array: the raw bytes followed by
    // a zero tail (which carries the null terminator when there is room for it).
    if (const auto *s = dyn_cast<StringLiterals>(init))
    {
        if (const auto arr = dyn_pointer_cast<ArrayType>(targetType))
        {
            const std::string bytes = decodeStringLiteral(s->literal);
            out.push_back(StaticInit::str(bytes, /*nullTerminated=*/false));
            const long long pad =
                static_cast<long long>(arr->getSize()) - static_cast<long long>(bytes.size());
            if (pad > 0)
                out.push_back(StaticInit::zero(pad));
            return;
        }
    }
    // A string literal initializing a `char *` is decayed to `&"..."` by the
    // analyzer; store a pointer to the interned string (TACKY assigns the label
    // and emits the backing bytes).
    if (const auto *u = dyn_cast<UnaryExpr>(init);
        u && u->op == "&" && dyn_pointer_cast<PointerType>(targetType))
    {
        if (const auto *s = dyn_cast<StringLiterals>(u->operand.get()))
        {
            out.push_back(StaticInit::ptrString(decodeStringLiteral(s->literal)));
            return;
        }
    }

    // A static address constant (&x, a decayed static array, &a[i], &s.m,
    // addr ± constant, pointer casts): a pointer into the named static
    // object's image, with any constant byte offset folded in.
    if (isPointer(targetType))
    {
        std::string label;
        long long offset = 0;
        if (foldStaticAddr(init, label, offset))
        {
            out.push_back(StaticInit::ptrLabel(std::move(label), offset));
            return;
        }
    }

    if (isDouble(targetType))
    {
        double d;
        long long i;
        if (evalConstDouble(init, d))
            out.push_back(StaticInit::dbl(d));
        else if (evalConstInt(init, i))
            out.push_back(
                StaticInit::dbl(isUnsigned(init->resolvedType)
                                    ? static_cast<double>(static_cast<unsigned long long>(i))
                                    : static_cast<double>(i)));
        else
            out.push_back(StaticInit::dbl(0.0));
        return;
    }

    // Integer or pointer target: fold to an integer, narrowed to its width.
    long long v = 0;
    long long i;
    double d;
    if (evalConstInt(init, i))
        v = i;
    else if (evalConstDouble(init, d))
        v = isUnsigned(targetType) ? static_cast<long long>(static_cast<unsigned long long>(d))
                                   : static_cast<long long>(d);
    v = reduceToType(v, targetType);
    const long long width = sizeOfType(targetType);
    out.push_back(width == 8   ? StaticInit::i64(v)
                  : width == 1 ? StaticInit::i8(v)
                               : StaticInit::i32(v));
}

// Deduce the outer length of an unsized array `var.type` (an ArrayType with
// std::nullopt size) from its initializer, rewriting the initializer into
// the canonical nested shape for the now-complete type. Returns false
// (having reported) when the type or initializer is invalid.
bool SemanticAnalyzer::deduceUnsizedArrayInit(VarDecl &variable)
{
    auto arr = dyn_pointer_cast<ArrayType>(variable.type);
    const auto elem = arr->getInner();

    // The element type must be complete: `int m[][] = ...` (element int[])
    // has no extent to deduce inner dimensions against.
    if (!isComplete(elem))
    {
        error(variable.getLine(), variable.getCol(),
              "array element type must be complete, got " + elem->toString() + ".");
        return false;
    }

    analyzeExpr(*variable.initialization);
    Expression *init = variable.initialization.get();

    // char a[] = "hi";
    const StringLiterals *strLit = dyn_cast<StringLiterals>(init);
    if (strLit)
    {
        if (!isCharacter(elem))
        {
            error(variable.getLine(), variable.getCol(),
                  "string literal cannot initialize non-character array " +
                      variable.type->toString() + ".");
            return false;
        }
        variable.type = std::make_shared<ArrayType>(elem, decodedLength(strLit->literal));
        return true;
    }

    if (auto *braced = dyn_cast<InitExpr>(init))
    {
        // C89 forbids an empty initializer, so `{}` is rejected here.
        if (braced->elements.empty())
        {
            error(variable.getLine(), variable.getCol(), "empty initializer lists are not allowed");
            return false;
        }
        // char a[] = {"hi"}; — a lone string literal in redundant braces.
        if (isCharacter(elem) && braced->elements.size() == 1 &&
            isa<StringLiterals>(braced->elements[0].get()))
        {
            if (!isCharacter(elem))
            {
                error(variable.getLine(), variable.getCol(),
                      "string literal cannot initialize non-character array " +
                          variable.type->toString() + ".");
                return false;
            }
            const auto *s = cast<StringLiterals>(braced->elements[0].get());
            variable.initialization = std::move(braced->elements[0]);
            variable.type = std::make_shared<ArrayType>(elem, decodedLength(s->literal));
            return true;
        }
        // int a[] = {...}: normalize against the (unsized) element type,
        // then deduce the outer length from the normalized list.
        auto norm =
            normalizeBraced(variable.type, braced->elements, variable.getLine(), variable.getCol());
        if (!norm)
            return false;
        auto *normList = cast<InitExpr>(norm.get());
        variable.type = std::make_shared<ArrayType>(elem, normList->elements.size());
        normList->resolvedType = variable.type;
        variable.initialization = std::move(norm);
        return true;
    }

    // A scalar initializer cannot size an array (the string case is handled
    // above; a non-1D element type rejects the string too).
    error(variable.getLine(), variable.getCol(),
          "cannot initialize array type " + variable.type->toString() +
              " with a scalar initializer.");
    return false;
}

} // namespace cc::sema
