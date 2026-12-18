#include "SemanticAnalyzer.h"

namespace cc::sema
{
using namespace cc::types;
using namespace cc::ast;
using namespace cc::diag;

bool SemanticAnalyzer::evalConstDouble(const Expression *e, double &out)
{
    if (!e)
        return false;
    switch (e->getKind())
    {
    case NodeKind::FloatingLiterals:
    {
        const auto *lit = cast<FloatingLiterals>(e);
        out = lit->value;
        return true;
    }
    case NodeKind::UnaryExpr:
    {
        const auto *u = cast<UnaryExpr>(e);
        double v;
        if (!evalConstDouble(u->operand.get(), v))
            return false;
        if (u->op == "-")
            out = -v;
        else if (u->op == "+")
            out = v;
        else
            return false;

        return true;
    }
    case NodeKind::BinaryExpr:
    {
        const auto *b = cast<BinaryExpr>(e);
        double l, r;
        if (!evalConstDouble(b->left.get(), l) || !evalConstDouble(b->right.get(), r))
            return false;
        const auto &op = b->binaryOp;
        if (op == "+")
            out = l + r;
        else if (op == "-")
            out = l - r;
        else if (op == "*")
            out = l * r;
        else if (op == "/")
            out = l / r;
        else
            return false; // comparisons/logicals are int-typed, not folded here
        return true;
    }
    case NodeKind::CastExpr:
    {
        const auto *c = cast<CastExpr>(e);
        if (isDouble(c->operand->resolvedType))
            return evalConstDouble(c->operand.get(), out); // double -> double
        long long v;
        if (!evalConstInt(c->operand.get(), v)) // int -> double
            return false;
        out = isUnsigned(c->operand->resolvedType)
                  ? static_cast<double>(static_cast<unsigned long long>(v))
                  : static_cast<double>(v);
        return true;
    }
    default:
        return false;
    }
}

// Fold an integer constant expression. Returns false for anything with a
// runtime value (variable reads, calls, non-constant operands).
bool SemanticAnalyzer::evalConstInt(const Expression *e, long long &out)
{
    if (!e)
        return false;
    switch (e->getKind())
    {
    case NodeKind::IntLiterals:
    {
        const auto *lit = cast<IntLiterals>(e);
        try
        {
            out = lit->value;
        }
        catch (...)
        {
            return false;
        }
        return true;
    }
    case NodeKind::UnaryExpr:
    {
        const auto *u = cast<UnaryExpr>(e);
        long long v;
        if (!evalConstInt(u->operand.get(), v))
            return false;
        if (u->op == "-")
            out = -v;
        else if (u->op == "+")
            out = v;
        else if (u->op == "~")
            out = ~v;
        else if (u->op == "!")
            out = !v;
        else
            return false;
        // `-` / `~` on an unsigned operand wrap mod 2^width; the reduction to
        // the result type makes that happen. `!` already yields int 0/1.
        out = reduceToType(out, u->resolvedType);
        return true;
    }
    case NodeKind::BinaryExpr:
    {
        const auto *b = cast<BinaryExpr>(e);
        long long l, r;
        if (!evalConstInt(b->left.get(), l) || !evalConstInt(b->right.get(), r))
            return false;
        const auto &op = b->binaryOp;
        // Operands have already been converted to their common type, so the
        // left operand's type is the domain the op runs in (and for shifts it
        // is the left operand that picks signed-arithmetic vs. logical).
        const auto opType = b->left->resolvedType;
        const bool uns = isUnsigned(opType);
        const int sz = typeSize(opType);

        if (op == "+")
            out = l + r;
        else if (op == "-")
            out = l - r;
        else if (op == "*")
            out = l * r;
        else if (op == "/")
        {
            if (r == 0)
                return false;
            if (uns)
                out = sz == 8 ? static_cast<long long>(static_cast<unsigned long long>(l) /
                                                       static_cast<unsigned long long>(r))
                              : static_cast<unsigned int>(l) / static_cast<unsigned int>(r);
            else
                out = sz == 8 ? l / r : static_cast<int>(l) / static_cast<int>(r);
        }
        else if (op == "%")
        {
            if (r == 0)
                return false;
            if (uns)
                out = sz == 8 ? static_cast<long long>(static_cast<unsigned long long>(l) %
                                                       static_cast<unsigned long long>(r))
                              : static_cast<unsigned int>(l) % static_cast<unsigned int>(r);
            else
                out = sz == 8 ? l % r : static_cast<int>(l) % static_cast<int>(r);
        }
        else if (op == "&")
            out = l & r;
        else if (op == "|")
            out = l | r;
        else if (op == "^")
            out = l ^ r;
        else if (op == "<<")
            // Signed left shift overflows: shift in the unsigned long long
            // domain so constant folding never hits C++ host UB.
            out = static_cast<long long>(static_cast<unsigned long long>(l) << r);
        else if (op == ">>")
        {
            if (uns)
                out = sz == 8 ? static_cast<long long>(static_cast<unsigned long long>(l) >> r)
                              : static_cast<unsigned int>(l) >> r;
            else
                out = sz == 8 ? l >> r : static_cast<int>(l) >> r;
        }
        else if (op == "<")
            out = uns ? (sz == 8 ? static_cast<unsigned long long>(l) <
                                       static_cast<unsigned long long>(r)
                                 : static_cast<unsigned int>(l) < static_cast<unsigned int>(r))
                      : (sz == 8 ? l < r : static_cast<int>(l) < static_cast<int>(r));
        else if (op == ">")
            out = uns ? (sz == 8 ? static_cast<unsigned long long>(l) >
                                       static_cast<unsigned long long>(r)
                                 : static_cast<unsigned int>(l) > static_cast<unsigned int>(r))
                      : (sz == 8 ? l > r : static_cast<int>(l) > static_cast<int>(r));
        else if (op == "<=")
            out = uns ? (sz == 8 ? static_cast<unsigned long long>(l) <=
                                       static_cast<unsigned long long>(r)
                                 : static_cast<unsigned int>(l) <= static_cast<unsigned int>(r))
                      : (sz == 8 ? l <= r : static_cast<int>(l) <= static_cast<int>(r));
        else if (op == ">=")
            out = uns ? (sz == 8 ? static_cast<unsigned long long>(l) >=
                                       static_cast<unsigned long long>(r)
                                 : static_cast<unsigned int>(l) >= static_cast<unsigned int>(r))
                      : (sz == 8 ? l >= r : static_cast<int>(l) >= static_cast<int>(r));
        else if (op == "==")
            out = l == r;
        else if (op == "!=")
            out = l != r;
        else if (op == "&&")
            out = l && r;
        else if (op == "||")
            out = l || r;
        else
            return false;

        // Reduce the result to the node's type so the next step in the fold
        // sees the canonical value (comparisons/logicals are int 0/1 already).
        out = reduceToType(out, b->resolvedType);
        return true;
    }
    case NodeKind::CastExpr:
    {
        const auto *c = cast<CastExpr>(e);
        if (isDouble(c->operand->resolvedType))
        {
            // double -> integer cast: truncate toward zero, then narrow. An
            // unsigned target must convert through unsigned long long, since a
            // value >= 2^63 overflows a signed long long (UB / wrong bits).
            double dv;
            if (!evalConstDouble(c->operand.get(), dv))
                return false;
            const long long bits = isUnsigned(c->type)
                                       ? static_cast<long long>(static_cast<unsigned long long>(dv))
                                       : static_cast<long long>(dv);
            out = reduceToType(bits, c->type);
            return true;
        }
        long long v;
        if (!evalConstInt(c->operand.get(), v))
            return false;
        // Apply the cast's value conversion at compile time: reduce to the
        // target type's width and signedness (long / unsigned long keep all 64).
        out = reduceToType(v, c->type);
        return true;
    }
    default:
        return false;
    }
}

// Fold a static-duration *object designator* — the base of a member access
// or an array subscript — into (label, byte offset). Accepts static
// variables of any type, nested members (`&s.inner.m`), and subscripts
// into static arrays (`&arr[i].m`). A pointer variable's *value* is not
// known at translation time and automatic objects have no label, so
// neither folds; callers only reach this from validated member/subscript
// bases.
bool SemanticAnalyzer::foldStaticObjectAddr(const Expression *e, std::string &label,
                                            long long &offset)
{
    if (const auto *v = dyn_cast<VariableExpr>(e))
    {
        if (!v->symbol || v->symbol->duration != StorageDuration::Static)
            return false;
        label = v->symbol->uniqueName;
        offset = 0;
        return true;
    }
    if (const auto *m = dyn_cast<MemberExpr>(e); m && !m->isArrow)
    {
        std::string base;
        long long baseOff;
        if (!foldStaticObjectAddr(m->object.get(), base, baseOff))
            return false;
        const StructLayout *layout = structLayoutOf(m->object->resolvedType);
        if (!layout)
            return false;
        for (const auto &mem : layout->members)
            if (mem.name == m->field)
            {
                label = std::move(base);
                offset = baseOff + mem.offset;
                return true;
            }
        return false;
    }
    if (const auto *sub = dyn_cast<SubscriptExpr>(e))
    {
        // arr[i]: the (decayed) base is an address expression (&arr,
        // &m[1], &s.arr); scale the constant index by the element size.
        std::string base;
        long long baseOff;
        if (!foldStaticAddr(sub->lvalue.get(), base, baseOff))
            return false;
        long long idx;
        if (!evalConstInt(sub->index.get(), idx))
            return false;
        const auto ptr = dyn_pointer_cast<PointerType>(sub->lvalue->resolvedType);
        if (!ptr)
            return false;
        label = std::move(base);
        offset = baseOff + idx * sizeOfType(ptr->getInner());
        return true;
    }
    return false;
}

// Fold a static *address constant* — an expression whose value is the
// address of a static-duration object, known at translation time — into
// (label, byte offset): `&obj`, a decayed array designator, `&a[i]`,
// `&s.m`, `addr ± constant`, and pointer-to-pointer casts of those.
// Everything else (automatic objects, pointer-variable values, runtime
// expressions) folds to false, keeping non-constant static initializers
// rejected.
bool SemanticAnalyzer::foldStaticAddr(const Expression *e, std::string &label, long long &offset)
{
    if (!e)
        return false;
    switch (e->getKind())
    {
    case NodeKind::VariableExpr:
    {
        // A bare array designator decays to &array[0]. Only arrays qualify
        // here: a bare scalar/struct/pointer variable denotes its object's
        // *contents*, not its address (`&obj` is handled below).
        const auto *v = cast<VariableExpr>(e);
        if (!v->symbol || v->symbol->duration != StorageDuration::Static ||
            !isArray(v->resolvedType))
            return false;
        label = v->symbol->uniqueName;
        offset = 0;
        return true;
    }
    case NodeKind::UnaryExpr:
    {
        const auto *u = cast<UnaryExpr>(e);
        if (u->op != "&")
            return false;
        const Expression *op = u->operand.get();
        if (const auto *v = dyn_cast<VariableExpr>(op))
        {
            // &obj: any static-duration object, scalar or aggregate.
            if (!v->symbol || v->symbol->duration != StorageDuration::Static)
                return false;
            label = v->symbol->uniqueName;
            offset = 0;
            return true;
        }
        if (const auto *sub = dyn_cast<SubscriptExpr>(op))
        {
            // &a[i]: the base must be a static array object. A pointer
            // variable's value is not an address constant, and foldStaticAddr
            // only folds array designators / &array bare, so `p[i]` on a
            // pointer variable p is rejected here.
            std::string base;
            long long baseOff;
            if (!foldStaticAddr(sub->lvalue.get(), base, baseOff))
                return false;
            long long idx;
            if (!evalConstInt(sub->index.get(), idx))
                return false;
            const auto ptr = dyn_pointer_cast<PointerType>(sub->lvalue->resolvedType);
            if (!ptr)
                return false;
            label = std::move(base);
            offset = baseOff + idx * sizeOfType(ptr->getInner());
            return true;
        }
        if (const auto *m = dyn_cast<MemberExpr>(op); m && !m->isArrow)
        {
            // &s.m / &s.inner.m / &arr[i].m: static object + member offset.
            // (`p->m` loads p's value, so it is never an address constant.)
            std::string base;
            long long baseOff;
            if (!foldStaticObjectAddr(m->object.get(), base, baseOff))
                return false;
            const StructLayout *layout = structLayoutOf(m->object->resolvedType);
            if (!layout)
                return false;
            for (const auto &mem : layout->members)
                if (mem.name == m->field)
                {
                    label = std::move(base);
                    offset = baseOff + mem.offset;
                    return true;
                }
            return false;
        }
        return false;
    }
    case NodeKind::BinaryExpr:
    {
        const auto *b = cast<BinaryExpr>(e);
        if (b->binaryOp != "+" && b->binaryOp != "-")
            return false;
        // addr ± constant: scale the integer by the pointee size. Both
        // orders are accepted for '+' (int + ptr is legal C); '-' only
        // with the pointer on the left.
        std::string base;
        long long baseOff;
        long long idx;
        if (foldStaticAddr(b->left.get(), base, baseOff) && evalConstInt(b->right.get(), idx))
        {
            const auto ptr = dyn_pointer_cast<PointerType>(b->left->resolvedType);
            if (!ptr)
                return false;
            label = std::move(base);
            offset = baseOff + (b->binaryOp == "+" ? idx : -idx) * sizeOfType(ptr->getInner());
            return true;
        }
        if (b->binaryOp == "+" && evalConstInt(b->left.get(), idx) &&
            foldStaticAddr(b->right.get(), base, baseOff))
        {
            const auto ptr = dyn_pointer_cast<PointerType>(b->right->resolvedType);
            if (!ptr)
                return false;
            label = std::move(base);
            offset = baseOff + idx * sizeOfType(ptr->getInner());
            return true;
        }
        return false;
    }
    case NodeKind::CastExpr:
    {
        // Pointer-to-pointer casts (including void *) preserve the address;
        // a cast to an integer type is no longer an address constant.
        const auto *c = cast<CastExpr>(e);
        if (!isPointer(c->type) || !c->operand || !isPointer(c->operand->resolvedType))
            return false;
        return foldStaticAddr(c->operand.get(), label, offset);
    }
    default:
        return false;
    }
}

// Is `e` a valid initializer for a static-duration object? Integer constant
// expressions, string literals, null, static address constants (&var, decayed
// arrays, &a[i], &s.m, addr ± constant, pointer casts), and constant
// brace lists qualify; anything with a runtime value does not.
bool SemanticAnalyzer::isConstantInitializer(const Expression *e)
{
    if (!e)
        return false;
    long long tmp;
    double tmp_d;
    if (evalConstInt(e, tmp))
        return true;
    if (evalConstDouble(e, tmp_d))
        return true;
    if (isa<StringLiterals>(e))
        return true;
    if (isNullPointerConstant(e))
        return true;
    std::string label;
    long long offset;
    if (foldStaticAddr(e, label, offset))
        return true;
    if (const auto *in = dyn_cast<InitExpr>(e))
    {
        for (const auto &el : in->elements)
            if (!isConstantInitializer(el.get()))
                return false;
        return true;
    }
    return false;
}

} // namespace cc::sema
