#include "SemanticAnalyzer.h"

bool SemanticAnalyzer::isNullPointerConstant(const Expression *e)
{
    if (!e)
        return false;
    if (const auto *lit = dyn_cast<IntLiterals>(e))
        return lit->value == 0;
    if (const auto *cast = dyn_cast<CastExpr>(e))
    {
        const auto ptr = std::dynamic_pointer_cast<PointerType>(cast->type);
        if (!ptr)
            return false;
        if (!std::dynamic_pointer_cast<VoidType>(ptr->getInner()))
            return false;
        return isNullPointerConstant(cast->operand.get());
    }
    return false;
}

// Reconcile an already-analyzed rvalue to `target` by wrapping it in a
// synthesized CastExpr when the types differ. The new node is pre-typed and is
// NOT re-run through analyzeExpr. Codegen later lowers these into the actual
// sign-extend / truncate.
std::unique_ptr<Expression> SemanticAnalyzer::convertTo(std::unique_ptr<Expression> e,
                                                        const std::shared_ptr<Type> &target)
{
    if (e->resolvedType->equals(*target))
        return e;
    int line = e->getLine(), col = e->getCol();
    auto cast = std::make_unique<CastExpr>(target, std::move(e), line, col);
    cast->resolvedType = target;
    cast->isLvalue = false;
    return cast;
}

// Integer promotion of a single operand: a character-typed rvalue is promoted
// to int in place (e.g. unary `-`/`~` and shift left operands operate on the
// promoted value, so `-uc` is int -1 rather than wrapping in unsigned char).
void SemanticAnalyzer::promote(std::unique_ptr<Expression> &e)
{
    if (isCharacter(e->resolvedType))
        e = convertTo(std::move(e), IntType::getInstance());
}

// C's assignment conversions, shared by `=`, initializers, `return`, and call
// arguments: an rvalue is assignable to a target when the types are equal, both
// are arithmetic, or the target is a pointer and the rvalue is a null pointer
// constant. Notably int<->pointer, double<->pointer, and mismatched pointer
// types are NOT assignable. (Array-to-pointer decay is handled separately by
// callers via canDecayTo.)
bool SemanticAnalyzer::isAssignmentCompatible(const std::shared_ptr<Type> &target,
                                              const Expression *rhs)
{
    const auto &src = rhs->resolvedType;
    if (src->equals(*target))
        return true;
    if ((isInteger(src) || isDouble(src)) && (isInteger(target) || isDouble(target)))
        return true;
    if (isPointer(target) && isNullPointerConstant(rhs))
        return true;
    // void * converts to/from any other object pointer type, either direction
    // (but never to/from a non-pointer such as an integer).
    if (isPointer(target) && isPointer(src) && (isVoidPointer(target) || isVoidPointer(src)))
        return true;
    return false;
}

// Validate an assignment-style conversion and, when valid, return the rvalue
// converted to the target type (arithmetic conversion or null-constant ->
// pointer). On a type mismatch, report an error and return the rvalue as-is.
std::unique_ptr<Expression>
SemanticAnalyzer::convertByAssignment(std::unique_ptr<Expression> e,
                                      const std::shared_ptr<Type> &target, int line, int col)
{
    if (!isAssignmentCompatible(target, e.get()))
    {
        error(line, col,
              "cannot convert " + e->resolvedType->toString() + " to " + target->toString());
        return e;
    }
    return convertTo(std::move(e), target);
}

// Array-to-pointer decay: in any value context an array becomes a pointer to
// its first element. We synthesize &arr typed as pointer-to-element (same
// address, scalar type) so the rest of the pipeline reuses the address-of
// path. Non-array expressions pass through unchanged.
std::unique_ptr<Expression> SemanticAnalyzer::decayArray(std::unique_ptr<Expression> e)
{
    const auto arr = std::dynamic_pointer_cast<ArrayType>(e->resolvedType);
    if (!arr)
        return e;
    int line = e->getLine(), col = e->getCol();
    auto addr = std::make_unique<UnaryExpr>(line, col, "&", std::move(e));
    addr->resolvedType = std::make_shared<PointerType>(arr->getInner());
    addr->isLvalue = false;
    return addr;
}

// analyzeExpr followed by array-to-pointer decay, for sub-expressions used as
// rvalues. Contexts that need the array itself (operands of `&`, `sizeof`, and
// the target of an assignment) call analyzeExpr directly instead.
void SemanticAnalyzer::analyzeAndDecay(std::unique_ptr<Expression> &slot)
{
    analyzeExpr(*slot);
    slot = decayArray(std::move(slot));
}

// A parameter declared with array type is adjusted to a pointer to its element
// type (the outermost dimension is dropped). Applied before the function type
// is built so that declarations differing only in that dimension still match.
std::shared_ptr<Type> SemanticAnalyzer::adjustParamType(const std::shared_ptr<Type> &t)
{
    if (const auto arr = std::dynamic_pointer_cast<ArrayType>(t))
        return std::make_shared<PointerType>(arr->getInner());
    return t;
}

// Reject array types whose element is incomplete, anywhere in a declared type.
// The element of an array must have a known size, so void[3] is illegal — and
// so are the nested forms void[3][4] and void(*)[3] reached through pointers,
// arrays, and function parameter/return types. An unsized outermost dimension
// (`int a[]`, `int f(int m[])`) is legal — it decays to a pointer — but an
// omitted *inner* dimension (`int m[][]`) is not, because the element type
// int[] then has no known extent.
void SemanticAnalyzer::validateType(const std::shared_ptr<Type> &t, int line, int col)
{
    if (const auto a = std::dynamic_pointer_cast<ArrayType>(t))
    {
        if (!isComplete(a->getInner()))
            error(line, col,
                  "array element type must be complete, got " + a->getInner()->toString() + ".");
        // Descend only through a complete element: an incomplete element
        // (int[], a void array) has no structure left to validate.
        if (isComplete(a->getInner()))
            validateType(a->getInner(), line, col);
    }
    else if (const auto p = std::dynamic_pointer_cast<PointerType>(t))
    {
        validateType(p->getInner(), line, col);
    }
    else if (const auto f = std::dynamic_pointer_cast<FunctionType>(t))
    {
        for (const auto &pt : f->paramTypes)
            validateType(pt, line, col);
        validateType(f->returnType, line, col);
    }
}

// A parameter is validated against its declared type, before array-to-pointer
// adjustment: a void parameter is meaningless, and an array parameter's
// element type must be complete (void foo[3] adjusts to void * but is still
// illegal because the pre-adjustment element type is incomplete).
void SemanticAnalyzer::validateParam(const Parameter &param)
{
    if (isVoid(param.type))
        error(param.line, param.col, "parameter '" + param.name + "' has type void.");
    validateType(param.type, param.line, param.col);
}

// Rewrite every struct tag occurring in a used type to its resolved (mangled)
// name, so that shadowed same-named structs stay distinct in the layout table
// and downstream. A source tag (one with no '.') must already be in scope;
// an unresolvable reference is a use of an undeclared struct type. The '.' in
// a mangled name marks an already-resolved tag, making this idempotent.
void SemanticAnalyzer::resolveTags(const std::shared_ptr<Type> &t, int line, int col)
{
    if (const auto s = std::dynamic_pointer_cast<StructType>(t))
    {
        if (s->getName().find('.') != std::string::npos)
            return; // already resolved
        const auto sym = symbolTable.find(s->getName(), Kind::STRUCT_TAG);
        if (!sym)
        {
            error(line, col, "use of undeclared struct type '" + s->getName() + "'.");
            return;
        }
        s->setName(sym->uniqueName);
    }
    else if (const auto p = std::dynamic_pointer_cast<PointerType>(t))
        resolveTags(p->getInner(), line, col);
    else if (const auto a = std::dynamic_pointer_cast<ArrayType>(t))
        resolveTags(a->getInner(), line, col);
    else if (const auto f = std::dynamic_pointer_cast<FunctionType>(t))
    {
        for (const auto &pt : f->paramTypes)
            resolveTags(pt, line, col);
        resolveTags(f->returnType, line, col);
    }
}

size_t SemanticAnalyzer::decodedLength(const std::string &s)
{
    // s is "..." (with outer quotes)
    size_t n = 0;
    for (size_t i = 1; i + 1 < s.size(); ++i)
    {
        if (s[i] == '\\')
            ++i; // skip the backslash, count the next char as 1
        ++n;
    }
    return n + 1; // +1 for null terminator
}

void SemanticAnalyzer::analyzeExpr(Expression &expr)
{
    switch (expr.getKind())
    {
    case NodeKind::IntLiterals:
    {
        auto *x = cast<IntLiterals>(&expr);
        x->resolvedType = x->type; // parser typed it Int or Long by value/suffix
        x->isLvalue = false;
        break;
    }
    case NodeKind::FloatingLiterals:
    {
        auto *x = cast<FloatingLiterals>(&expr);
        x->resolvedType = x->type;
        x->isLvalue = false;
        break;
    }
    case NodeKind::StringLiterals:
    {
        auto *x = cast<StringLiterals>(&expr);
        const size_t size = decodedLength(x->literal);
        const auto type = CharType::getInstance();
        auto stringType = std::make_shared<ArrayType>(type, size);
        x->resolvedType = stringType;
        // A string literal is an array object with static storage, hence an
        // lvalue (`&"..."` is valid). Assignment to it is still rejected by the
        // non-modifiable-array rule.
        x->isLvalue = true;
        break;
    }
    case NodeKind::AssignExpr:
    {
        auto *x = cast<AssignExpr>(&expr);
        analyzeExpr(*x->lhs);
        analyzeAndDecay(x->rhs);

        const auto lType = x->lhs->resolvedType;
        const auto rType = x->rhs->resolvedType;
        if (!x->lhs->isLvalue)
        {
            error(x->lhs->getLine(), x->lhs->getCol(),
                  "Left expression must be an lvalue, got rvalue of type: " + lType->toString() +
                      ".");
        }
        // Arrays are non-modifiable lvalues: assigning to one (or to a
        // dereferenced pointer-to-array) is a constraint violation.
        if (isArray(lType))
        {
            error(x->lhs->getLine(), x->lhs->getCol(),
                  "cannot assign to an array (type " + lType->toString() + ").");
        }

        if (x->op == "=")
        {
            // Copying a whole struct needs a complete type on both sides.
            if (!isComplete(lType))
                error(x->lhs->getLine(), x->lhs->getCol(),
                      "cannot assign to incomplete type " + lType->toString() + ".");
            x->rhs =
                convertByAssignment(std::move(x->rhs), lType, x->lhs->getLine(), x->lhs->getCol());
        }
        else if (x->op == "+=" || x->op == "-=")
        {
            if (!isScalar(lType))
            {
                error(x->lhs->getLine(), x->lhs->getCol(),
                      "Arithmetic assignment needs integer or pointer for left expression, got " +
                          lType->toString() + ".");
            }
            else if (isPointer(lType))
            {
                // ptr += n / ptr -= n: the right operand is an integer offset.
                if (!isInteger(rType))
                    error(x->rhs->getLine(), x->rhs->getCol(),
                          "Pointer compound assignment needs an integer right expression, got " +
                              rType->toString() + ".");
            }
            else if (!isInteger(rType) && !isDouble(rType))
            {
                error(x->rhs->getLine(), x->rhs->getCol(),
                      "Arithmetic assignment needs an arithmetic right expression, got " +
                          rType->toString() + ".");
            }
        }
        else if (x->op == "*=" || x->op == "/=" || x->op == "%=")
        {
            // '%=' is integer-only; '*='/'/=' also accept floating-point operands.
            const bool modulo = x->op == "%=";
            auto ok = [&](const std::shared_ptr<Type> &t)
            { return modulo ? isInteger(t) : (isInteger(t) || isDouble(t)); };
            const std::string need = modulo ? "integer" : "arithmetic";
            if (!ok(lType))
                error(x->lhs->getLine(), x->lhs->getCol(),
                      "Arithmetic assignment needs " + need + " for left expression, got " +
                          lType->toString() + ".");
            if (!ok(rType))
                error(x->rhs->getLine(), x->rhs->getCol(),
                      "Arithmetic assignment needs " + need + " for right expression, got " +
                          rType->toString() + ".");
        }
        else if (x->op == "&=" || x->op == "^=" || x->op == "|=" || x->op == "<<=" ||
                 x->op == ">>=")
        {
            if (!isInteger(lType))
            {
                error(x->lhs->getLine(), x->lhs->getCol(),
                      "Bitwise assignment needs integer for left expression, got " +
                          lType->toString() + ".");
            }
            if (!isInteger(rType))
            {
                error(x->rhs->getLine(), x->rhs->getCol(),
                      "Bitwise assignment needs integer for right expression, got " +
                          rType->toString() + ".");
            }
        }

        // For a compound arithmetic/bitwise assignment the op is done in place at
        // the lhs width, so the rhs must be widened/narrowed to match (a `long +=
        // int` would otherwise read an 8-byte operand from a 4-byte slot). Shifts
        // are excluded: the count is taken via %cl regardless of its width.
        const bool compoundInPlace = x->op == "+=" || x->op == "-=" || x->op == "*=" ||
                                     x->op == "/=" || x->op == "%=" || x->op == "&=" ||
                                     x->op == "^=" || x->op == "|=";
        const bool isShift = x->op == "<<=" || x->op == ">>=";
        if (isShift && isPointer(lType))
        {
            // Shifting a pointer is meaningless (rejected above); nothing to do.
        }
        else if (isShift)
        {
            // Shift counts keep their own type but travel as int, so ABI
            // legalization always moves a 4-byte operand into %ecx.
            x->rhs = convertTo(std::move(x->rhs), IntType::getInstance());
            if (isCharacter(lType))
                x->computeType = IntType::getInstance();
        }
        else if (compoundInPlace && isPointer(lType))
        {
            // Pointer compound assignment widens the offset to long (it is scaled
            // by the element size in TACKY, like ordinary pointer arithmetic).
            x->rhs = convertTo(std::move(x->rhs), LongType::getInstance());
        }
        else if ((compoundInPlace || isShift) && isCharacter(lType))
        {
            // A character lhs promotes to int: the op runs in the promoted/common
            // type and the result is converted back to char in TACKY. Shifts run
            // in the promoted lhs type (the count keeps its own type).
            const auto compute = isShift ? IntType::getInstance() : getCommonType(lType, rType);
            if (!isShift)
                x->rhs = convertTo(std::move(x->rhs), compute);
            x->computeType = compute;
        }
        else if (compoundInPlace && (isInteger(lType) || isDouble(lType)))
        {
            // A non-character arithmetic lhs. C89 3.3.16.2: the operator runs
            // in the common type of the two operands (so `int /= unsigned`
            // divides unsignedly, `int += double` computes in double). When
            // the common type differs from the lhs, do the op in the common
            // type and convert the result back (computeType); otherwise just
            // bring the rhs to the lhs type.
            const auto common = getCommonType(lType, rType);
            if (!common->equals(*lType))
            {
                x->rhs = convertTo(std::move(x->rhs), common);
                x->computeType = common;
            }
            else
            {
                x->rhs = convertTo(std::move(x->rhs), lType);
            }
        }

        x->resolvedType = x->lhs->resolvedType;
        x->isLvalue = false;
        break;
    }
    case NodeKind::BinaryExpr:
    {
        auto *x = cast<BinaryExpr>(&expr);
        analyzeAndDecay(x->left);
        analyzeAndDecay(x->right);

        const auto lType = x->left->resolvedType;
        const auto rType = x->right->resolvedType;

        if (isArithmeticOp(x->binaryOp))
        {
            if (x->binaryOp == "+" || x->binaryOp == "-")
            {
                if (!isScalar(lType))
                {
                    error(x->left->getLine(), x->left->getCol(),
                          "Arithmetic operator needs integer or pointer for left expression, "
                          "got " +
                              lType->toString() + ".");
                }
                if (!isScalar(rType))
                {
                    error(x->right->getLine(), x->right->getCol(),
                          "Arithmetic operator needs integer or pointer for right expression, "
                          "got " +
                              rType->toString() + ".");
                }

                bool leftIsPointer = isPointer(lType);
                bool rightIsPointer = isPointer(rType);

                // Pointer arithmetic scales by the pointed-to type's size, so it
                // needs a complete element type: no arithmetic on a void * (or
                // any pointer to an incomplete type).
                auto innerOf = [](const std::shared_ptr<Type> &t)
                { return std::dynamic_pointer_cast<PointerType>(t)->getInner(); };
                if (leftIsPointer && !isComplete(innerOf(lType)))
                    error(x->left->getLine(), x->left->getCol(),
                          "pointer arithmetic requires a complete pointee type, got " +
                              lType->toString() + ".");
                if (rightIsPointer && !isComplete(innerOf(rType)))
                    error(x->right->getLine(), x->right->getCol(),
                          "pointer arithmetic requires a complete pointee type, got " +
                              rType->toString() + ".");

                if (!leftIsPointer && !rightIsPointer)
                {
                    const bool bothArith = (isInteger(lType) || isDouble(lType)) &&
                                           (isInteger(rType) || isDouble(rType));
                    if (bothArith)
                    {
                        auto common = getCommonType(lType, rType);
                        x->left = convertTo(std::move(x->left), common);
                        x->right = convertTo(std::move(x->right), common);
                        x->resolvedType = common;
                    }
                    else
                    {
                        x->resolvedType = IntType::getInstance();
                    }
                }
                else if (leftIsPointer && !rightIsPointer)
                {
                    // ptr +/- int: the integer is the (scaled) offset. Widen it
                    // to long so codegen always scales a 64-bit index.
                    if (!isInteger(rType))
                        error(x->right->getLine(), x->right->getCol(),
                              "pointer arithmetic needs an integer operand, got " +
                                  rType->toString() + ".");
                    else
                        x->right = convertTo(std::move(x->right), LongType::getInstance());
                    x->resolvedType = lType;
                }
                else if (!leftIsPointer && rightIsPointer)
                {
                    // int + ptr is the only legal mixed form (int - ptr is not).
                    if (x->binaryOp == "-")
                        error(x->right->getLine(), x->right->getCol(),
                              "'-' Cannot have rhs as a pointer, got " + rType->toString() + ".");
                    if (!isInteger(lType))
                        error(x->left->getLine(), x->left->getCol(),
                              "pointer arithmetic needs an integer operand, got " +
                                  lType->toString() + ".");
                    else
                        x->left = convertTo(std::move(x->left), LongType::getInstance());
                    x->resolvedType = rType;
                }
                else if (leftIsPointer && rightIsPointer)
                {
                    if (x->binaryOp == "+")
                    {
                        error(x->right->getLine(), x->right->getCol(),
                              "'+' Cannot add pointers, got " + rType->toString() + ".");
                    }
                    if (!lType->equals(*rType) && x->binaryOp == "-")
                    {
                        error(x->right->getLine(), x->right->getCol(),
                              "Need pointers of same type for subtraction, got lhs:" +
                                  lType->toString() + ", rhs " + rType->toString() + ".");
                    }
                    // Pointer difference yields a signed element count (ptrdiff).
                    x->resolvedType = LongType::getInstance();
                }

                x->isLvalue = false;
            }
            else
            {
                // '%' is integer-only; '*' and '/' also accept floating-point operands.
                const bool allowDouble = (x->binaryOp != "%");
                auto acceptable = [&](const std::shared_ptr<Type> &t)
                { return isInteger(t) || (allowDouble && isDouble(t)); };
                const std::string need = allowDouble ? "arithmetic" : "integer";

                if (!acceptable(lType))
                {
                    error(x->left->getLine(), x->left->getCol(),
                          "Arithmetic operator needs " + need + " type for left expression, got " +
                              lType->toString() + ".");
                }
                if (!acceptable(rType))
                {
                    error(x->right->getLine(), x->right->getCol(),
                          "Arithmetic operator needs " + need + " type for right expression, got " +
                              rType->toString() + ".");
                }
                if (acceptable(lType) && acceptable(rType))
                {
                    auto common = getCommonType(lType, rType);
                    x->left = convertTo(std::move(x->left), common);
                    x->right = convertTo(std::move(x->right), common);
                    x->resolvedType = common;
                }
                else
                {
                    x->resolvedType = IntType::getInstance();
                }
                x->isLvalue = false;
            }
        }
        else if (isComparisonOp(x->binaryOp))
        {
            const bool isEquality = (x->binaryOp == "==" || x->binaryOp == "!=");

            if (!isScalar(lType))
            {
                error(x->left->getLine(), x->left->getCol(),
                      "Comparison operator needs integer or pointer for left expression, got " +
                          lType->toString() + ".");
            }
            if (!isScalar(rType))
            {
                error(x->right->getLine(), x->right->getCol(),
                      "Comparison operator needs integer or pointer for right expression, got " +
                          rType->toString() + ".");
            }

            if (isScalar(lType) && isScalar(rType))
            {
                const bool bothArith =
                    (isInteger(lType) || isDouble(lType)) && (isInteger(rType) || isDouble(rType));
                const bool bothPtr = isPointer(lType) && isPointer(rType);

                if (bothPtr && !lType->equals(*rType))
                {
                    // == and != also accept a void * against any object pointer
                    // (the common type is void *); the relational operators
                    // still require identical pointer types.
                    const bool voidOk =
                        isEquality && (isVoidPointer(lType) || isVoidPointer(rType));
                    if (!voidOk)
                        error(x->right->getLine(), x->right->getCol(),
                              "Comparison operator needs matching pointer types, left: " +
                                  lType->toString() + ", right: " + rType->toString() + ".");
                }
                else if (!bothArith && !bothPtr)
                {
                    const bool nullOK =
                        isEquality &&
                        ((isPointer(lType) && isNullPointerConstant(x->right.get())) ||
                         (isPointer(rType) && isNullPointerConstant(x->left.get())));
                    if (!nullOK)
                    {
                        error(x->right->getLine(), x->right->getCol(),
                              "Comparison operator needs both arithmetic or both pointer, "
                              "left: " +
                                  lType->toString() + ", right: " + rType->toString() + ".");
                    }
                }
            }

            if ((isInteger(lType) || isDouble(lType)) && (isInteger(rType) || isDouble(rType)))
            {
                auto common = getCommonType(lType, rType);
                x->left = convertTo(std::move(x->left), common);
                x->right = convertTo(std::move(x->right), common);
            }

            x->resolvedType = IntType::getInstance();
            x->isLvalue = false;
        }
        else if (isLogicalOp(x->binaryOp))
        {
            if (!isScalar(lType))
            {
                error(x->left->getLine(), x->left->getCol(),
                      "Logical operator needs integer or pointer for left expression, got " +
                          lType->toString() + ".");
            }
            if (!isScalar(rType))
            {
                error(x->right->getLine(), x->right->getCol(),
                      "Logical operator needs integer or pointer for right expression, got " +
                          rType->toString() + ".");
            }

            x->resolvedType = IntType::getInstance();
            x->isLvalue = false;
        }
        else if (isBitwiseOp(x->binaryOp))
        {
            if (!isInteger(lType))
            {
                error(x->left->getLine(), x->left->getCol(),
                      "Bitwise operator needs integer for left expression, got " +
                          lType->toString() + ".");
            }
            if (!isInteger(rType))
            {
                error(x->right->getLine(), x->right->getCol(),
                      "Bitwise operator needs integer for right expression, got " +
                          rType->toString() + ".");
            }

            else if (!(isInteger(lType) && isInteger(rType)))
            {
                x->resolvedType = IntType::getInstance();
            }
            else if (x->binaryOp == "<<" || x->binaryOp == ">>")
            {
                // Shift result is the (promoted) left operand's type; the shift
                // count type is independent, so the operands are not brought to a
                // common type. A char left operand promotes to int. The count is
                // widened to int so ABI legalization always moves a 4-byte
                // operand into %ecx (a wide/byte count would otherwise reach the
                // shift as movl %rax/%al, %ecx).
                promote(x->left);
                x->right = convertTo(std::move(x->right), IntType::getInstance());
                x->resolvedType = x->left->resolvedType;
            }
            else
            {
                auto common = getCommonType(lType, rType);
                x->left = convertTo(std::move(x->left), common);
                x->right = convertTo(std::move(x->right), common);
                x->resolvedType = common;
            }
            x->isLvalue = false;
        }
        else if (isComma(x->binaryOp))
        {
            x->resolvedType = rType;
            x->isLvalue = x->right->isLvalue;
        }
        break;
    }
    case NodeKind::CastExpr:
    {
        auto *x = cast<CastExpr>(&expr);
        analyzeAndDecay(x->operand);
        resolveTags(x->type, x->getLine(), x->getCol());
        validateType(x->type, x->getLine(), x->getCol());

        const auto &srcType = x->operand->resolvedType;
        // A cast to void discards the operand's value and accepts any operand
        // type, except one whose value can't be formed (an incomplete struct).
        // A void operand is fine. Every other cast is between scalars.
        if (isVoid(x->type))
        {
            if (!isVoid(srcType) && !isComplete(srcType))
                error(x->getLine(), x->getCol(),
                      "cannot cast incomplete type " + srcType->toString() + " to void.");
        }
        else if (!isScalar(srcType) || !isScalar(x->type))
        {
            error(x->getLine(), x->getCol(),
                  "can only cast between scalar types, got " + srcType->toString() + " and " +
                      x->type->toString() + ".");
        }
        // A pointer and a double share no representation, so neither converts to
        // the other; such a cast is a constraint violation.
        else if ((isPointer(srcType) && isDouble(x->type)) ||
                 (isDouble(srcType) && isPointer(x->type)))
        {
            error(x->getLine(), x->getCol(),
                  "cannot cast between pointer and double, got " + srcType->toString() + " and " +
                      x->type->toString() + ".");
        }

        x->resolvedType = x->type;
        x->isLvalue = false;
        break;
    }
    case NodeKind::FunctionCallExpr:
    {
        auto *x = cast<FunctionCallExpr>(&expr);
        analyzeFunctionCallExpr(*x);
        break;
    }
    case NodeKind::InitExpr:
    {
        auto *x = cast<InitExpr>(&expr);
        for (auto &element : x->elements)
        {
            analyzeExpr(*element);
        }
        x->resolvedType = IntType::getInstance();
        x->isLvalue = false;
        break;
    }
    case NodeKind::MemberExpr:
    {
        auto *x = cast<MemberExpr>(&expr);
        // `p->m` may apply to an array that decays to a pointer (e.g. an array
        // struct member: `s->arr->m`); a struct operand of `.` never decays.
        analyzeAndDecay(x->object);
        const auto &objType = x->object->resolvedType;
        const int objLine = x->object->getLine();
        const int objCol = x->object->getCol();

        auto recoverAsInt = [&]()
        {
            x->resolvedType = IntType::getInstance();
            x->isLvalue = true;
        };

        if (x->isArrow && !isPointer(objType))
        {
            error(objLine, objCol, "'->' needs pointer, received: " + objType->toString() + ".");
        }
        else if (!x->isArrow && isPointer(objType))
        {
            error(objLine, objCol, "'.' needs object, received: " + objType->toString() + ".");
        }

        std::shared_ptr<StructType> baseType;
        if (auto ptr = std::dynamic_pointer_cast<PointerType>(objType))
            baseType = std::dynamic_pointer_cast<StructType>(ptr->getInner());
        else
            baseType = std::dynamic_pointer_cast<StructType>(objType);

        if (!baseType)
        {
            error(objLine, objCol,
                  "expected struct or pointer to struct, got " + objType->toString() + ".");
            recoverAsInt();
            return;
        }

        // The struct must be complete to reach into it (this also rejects
        // `p->m` where p points to an incomplete struct).
        const StructLayout *layout = findStructLayout(baseType->getName());
        if (!layout)
        {
            error(objLine, objCol,
                  "member access on incomplete struct type " + baseType->toString() + ".");
            recoverAsInt();
            return;
        }

        auto it = std::find_if(layout->members.begin(), layout->members.end(),
                               [&](const MemberEntry &m) { return m.name == x->field; });
        if (it == layout->members.end())
        {
            error(x->getLine(), x->getCol(),
                  "no member '" + x->field + "' in " + baseType->toString() + ".");
            recoverAsInt();
            return;
        }

        x->resolvedType = it->type;
        // `p->m` is always an lvalue; `s.m` is an lvalue only when s is (so the
        // member of a struct returned by value is a non-lvalue, like the value).
        x->isLvalue = x->isArrow ? true : x->object->isLvalue;
        break;
    }
    case NodeKind::SizeOfExpr:
    {
        auto *x = cast<SizeOfExpr>(&expr);
        // The operand is analyzed for its type only: it is not decayed (sizeof
        // of an array is the whole array, not a pointer) and, since the result
        // folds to a constant, it is never evaluated. sizeof(type) uses the
        // type directly.
        std::shared_ptr<Type> operandType;
        if (x->expr)
        {
            analyzeExpr(*x->expr);
            operandType = x->expr->resolvedType;
        }
        else
        {
            resolveTags(x->type, x->getLine(), x->getCol());
            operandType = x->type;
        }

        // sizeof needs a complete object type; void, incomplete structs,
        // incomplete arrays, and function designators have no size.
        if (std::dynamic_pointer_cast<FunctionType>(operandType) || !isComplete(operandType))
            error(x->getLine(), x->getCol(),
                  "cannot apply sizeof to type " + operandType->toString() + ".");

        x->resolvedType = UnsignedLongType::getInstance();
        x->isLvalue = false;
        break;
    }
    case NodeKind::SubscriptExpr:
    {
        auto *x = cast<SubscriptExpr>(&expr);
        // a[i] == *(a + i): after decay both operands are values, one a pointer
        // and one an integer, in either order (i[a] is legal C). The result is
        // an lvalue of the pointed-to type.
        analyzeAndDecay(x->lvalue);
        analyzeAndDecay(x->index);

        const auto lt = x->lvalue->resolvedType;
        const auto it = x->index->resolvedType;

        std::shared_ptr<Type> elemType = IntType::getInstance();
        if (isPointer(lt) && isInteger(it))
        {
            elemType = std::dynamic_pointer_cast<PointerType>(lt)->getInner();
            x->index = convertTo(std::move(x->index), LongType::getInstance());
        }
        else if (isInteger(lt) && isPointer(it))
        {
            elemType = std::dynamic_pointer_cast<PointerType>(it)->getInner();
            x->lvalue = convertTo(std::move(x->lvalue), LongType::getInstance());
        }
        else
        {
            error(x->getLine(), x->getCol(),
                  "subscript needs one pointer/array operand and one integer operand, got '" +
                      lt->toString() + "' and '" + it->toString() + "'.");
        }

        // a[i] dereferences a + i, so the element type must be complete: a
        // void * (pointer to incomplete) cannot be subscripted.
        if (!isComplete(elemType))
            error(x->getLine(), x->getCol(), "cannot subscript a pointer to an incomplete type.");

        x->resolvedType = elemType;
        x->isLvalue = true;
        break;
    }
    case NodeKind::TernaryExpr:
    {
        auto *x = cast<TernaryExpr>(&expr);
        analyzeAndDecay(x->condition);
        analyzeAndDecay(x->thenBranch);
        analyzeAndDecay(x->elseBranch);

        if (!isScalar(x->condition->resolvedType))
        {
            error(x->condition->getLine(), x->condition->getCol(),
                  "required integer or pointer condition, received '" +
                      x->condition->resolvedType->toString() + "'.");
        }

        const auto tType = x->thenBranch->resolvedType;
        const auto eType = x->elseBranch->resolvedType;

        if (tType->equals(*eType))
        {
            // A struct-typed conditional must have a complete type so its value
            // can be materialized.
            if (isStruct(tType) && !isComplete(tType))
                error(x->getLine(), x->getCol(),
                      "conditional has incomplete struct type " + tType->toString() + ".");
            x->resolvedType = tType;
        }
        else if (isPointer(tType) && isNullPointerConstant(x->elseBranch.get()))
        {
            x->resolvedType = tType;
        }
        else if (isPointer(eType) && isNullPointerConstant(x->thenBranch.get()))
        {
            x->resolvedType = eType;
        }
        else if (isPointer(tType) && isPointer(eType) &&
                 (isVoidPointer(tType) || isVoidPointer(eType)))
        {
            // The common type of void * and any object pointer is void *; both
            // branches convert to it.
            auto voidPtr = std::make_shared<PointerType>(VoidType::getInstance());
            x->thenBranch = convertTo(std::move(x->thenBranch), voidPtr);
            x->elseBranch = convertTo(std::move(x->elseBranch), voidPtr);
            x->resolvedType = voidPtr;
        }
        else if ((isInteger(tType) || isDouble(tType)) && (isInteger(eType) || isDouble(eType)))
        {
            auto common = getCommonType(tType, eType);
            x->thenBranch = convertTo(std::move(x->thenBranch), common);
            x->elseBranch = convertTo(std::move(x->elseBranch), common);
            x->resolvedType = common;
        }
        else
        {
            error(x->getLine(), x->getCol(),
                  "ternary branches have incompatible types, then: '" + tType->toString() +
                      "', else: '" + eType->toString() + "'.");
            x->resolvedType = tType;
        }

        x->isLvalue = false;
        break;
    }
    case NodeKind::UnaryExpr:
    {
        auto *x = cast<UnaryExpr>(&expr);
        // `&*p` cancels: the dereference is never actually performed, so p may
        // point to an incomplete type. Type it as p's own type and skip the
        // deref's completeness check (which would wrongly reject `&*p`).
        if (x->op == "&")
        {
            if (auto *inner = dyn_cast<UnaryExpr>(x->operand.get()); inner && inner->op == "*")
            {
                analyzeAndDecay(inner->operand);
                const auto innerPtr =
                    std::dynamic_pointer_cast<PointerType>(inner->operand->resolvedType);
                if (!innerPtr)
                {
                    error(x->getLine(), x->getCol(),
                          "required pointer operand, received '" +
                              inner->operand->resolvedType->toString() + "'.");
                    x->resolvedType = IntType::getInstance();
                    x->isLvalue = false;
                    return;
                }
                inner->resolvedType = innerPtr->getInner();
                inner->isLvalue = true;
                x->resolvedType = inner->operand->resolvedType;
                x->isLvalue = false;
                return;
            }
        }

        analyzeExpr(*x->operand);
        // Value-context unary operators see a decayed operand; `&` wants the
        // array itself, and `++`/`--` need a modifiable lvalue (an array is
        // neither, so it is left to fail the lvalue/scalar checks below).
        if (x->op != "&" && x->op != "++" && x->op != "--")
            x->operand = decayArray(std::move(x->operand));
        if (x->op == "-" || x->op == "+" || x->op == "~")
        {
            // '~' is integer-only; unary '-'/'+' also accept floating-point.
            const bool ok = (x->op == "~") ? isInteger(x->operand->resolvedType)
                                           : (isInteger(x->operand->resolvedType) ||
                                              isDouble(x->operand->resolvedType));
            if (!ok)
            {
                error(x->getLine(), x->getCol(),
                      "required " + std::string(x->op == "~" ? "integer" : "arithmetic") +
                          " operand, received '" + x->operand->resolvedType->toString() + "'.");
            }
            // Character operands are promoted to int before the op, so `-uc`/`~uc`
            // can't wrap in char width. Wider types keep their type (`-longVal`
            // stays long).
            promote(x->operand);
            x->resolvedType = x->operand->resolvedType;
            x->isLvalue = false;
        }
        else if (x->op == "!")
        {
            if (!isScalar(x->operand->resolvedType))
            {
                error(x->getLine(), x->getCol(),
                      "required integer or pointer operand, received '" +
                          x->operand->resolvedType->toString() + "'.");
            }
            x->resolvedType = IntType::getInstance();
            x->isLvalue = false;
        }
        else if (x->op == "*")
        {
            auto resolvedType = x->operand->resolvedType;
            if (!isPointer(resolvedType))
            {
                error(x->getLine(), x->getCol(),
                      "required pointer operand, received '" +
                          x->operand->resolvedType->toString() + "'.");
                // to make sure nothing crashes downstream
                x->resolvedType = IntType::getInstance();
                x->isLvalue = true;
            }
            if (const auto pointerType = std::dynamic_pointer_cast<PointerType>(resolvedType))
            {
                if (!isComplete(pointerType->getInner()))
                    error(x->getLine(), x->getCol(),
                          "cannot dereference a pointer to incomplete type " +
                              pointerType->getInner()->toString() + ".");
                x->resolvedType = pointerType->getInner();
                x->isLvalue = true;
            }
        }
        else if (x->op == "&")
        {
            if (!x->operand->isLvalue)
            {
                error(x->getLine(), x->getCol(),
                      "required lvalue, received rvalue of type '" +
                          x->operand->resolvedType->toString() + "'.");
            }
            x->resolvedType = std::make_shared<PointerType>(x->operand->resolvedType);
            x->isLvalue = false;
        }
        else if (x->op == "++" || x->op == "--")
        {
            if (!x->operand->isLvalue)
            {
                error(x->getLine(), x->getCol(),
                      "required lvalue, received rvalue of type '" +
                          x->operand->resolvedType->toString() + "'.");
            }
            if (!isScalar(x->operand->resolvedType))
            {
                error(x->getLine(), x->getCol(),
                      "required integer or pointer operand, received '" +
                          x->operand->resolvedType->toString() + "'.");
            }
            x->resolvedType = x->operand->resolvedType;
            x->isLvalue = false;
        }
        break;
    }
    case NodeKind::VariableExpr:
    {
        auto *x = cast<VariableExpr>(&expr);
        auto sym = symbolTable.find(x->name, Kind::VARIABLE);
        if (!sym)
            sym = symbolTable.find(x->name, Kind::PARAMETER);
        if (!sym)
            sym = symbolTable.find(x->name, Kind::FUNCTION);

        if (!sym)
        {
            error(x->getLine(), x->getCol(), "use of undeclared identifier '" + x->name + "'.");
            x->resolvedType = IntType::getInstance(); // placeholder so downstream doesn't crash
            x->isLvalue = false;
        }
        else
        {
            x->resolvedType = sym->type;
            x->isLvalue = sym->kind != Kind::FUNCTION;
            x->symbol = sym;
        }
        break;
    }
    default:
        throw std::runtime_error("Reached invalid expression at line " +
                                 std::to_string(expr.getLine()) + ", col " +
                                 std::to_string(expr.getCol()));
    }
}

void SemanticAnalyzer::analyzeFunctionCallExpr(FunctionCallExpr &expr)
{
    std::string functionName = expr.functionName->name;
    const auto checkFunctionExistence = symbolTable.find(functionName, Kind::FUNCTION);
    if (checkFunctionExistence == nullptr)
    {
        error(expr.getLine(), expr.getCol(), "function " + functionName + " not declared");
        expr.resolvedType = IntType::getInstance();
    }
    else if (checkFunctionExistence->kind != Kind::FUNCTION)
    {
        error(expr.getLine(), expr.getCol(),
              "'" + functionName + "' is not a function (declared as " +
                  kindToString(checkFunctionExistence->kind) + " at line " +
                  std::to_string(checkFunctionExistence->line) + ").");
        expr.resolvedType = IntType::getInstance();
    }
    else
    {
        auto functionType = std::dynamic_pointer_cast<FunctionType>(checkFunctionExistence->type);
        expr.calleeVariadic = functionType->isVariadic;
        if ((functionType->isVariadic &&
             functionType->paramTypes.size() > expr.parameters.size()) ||
            (!functionType->isVariadic &&
             functionType->paramTypes.size() != expr.parameters.size()))
        {
            error(expr.getLine(), expr.getCol(),
                  "function call has " + std::to_string(expr.parameters.size()) +
                      " parameters. Expected " + std::to_string(functionType->paramTypes.size()));
        }
        else
        {
            for (int i = 0; i < (int)functionType->paramTypes.size(); i++)
            {
                analyzeAndDecay(expr.parameters[i]);
                // Passing a struct by value needs a complete parameter type.
                if (!isComplete(functionType->paramTypes[i]))
                    error(expr.getLine(), expr.getCol(),
                          "argument " + std::to_string(i + 1) + " has incomplete type " +
                              functionType->paramTypes[i]->toString() + ".");
                expr.parameters[i] =
                    convertByAssignment(std::move(expr.parameters[i]), functionType->paramTypes[i],
                                        expr.getLine(), expr.getCol());
            }
            for (int i = (int)functionType->paramTypes.size(); i < (int)expr.parameters.size(); i++)
            {
                analyzeAndDecay(expr.parameters[i]);
            }
        }
        // Calling a function whose return type is an incomplete struct can't
        // produce a usable value (a void return is fine — there's no value).
        if (!isVoid(functionType->returnType) && !isComplete(functionType->returnType))
            error(expr.getLine(), expr.getCol(),
                  "call to function returning incomplete type " +
                      functionType->returnType->toString() + ".");
        expr.resolvedType = functionType->returnType;
    }
    expr.isLvalue = false;
}

void SemanticAnalyzer::analyzeExprStmt(ExprStmt &exprStmt)
{
    analyzeExpr(*exprStmt.expr);
    // A full expression evaluated as a statement (an expression statement, or a
    // for-loop's init/condition/update clause) has its value discarded — which
    // requires a value to exist. A void expression is fine (there's no value),
    // but an incomplete struct/union type has no formable value: reject it.
    const auto &t = exprStmt.expr->resolvedType;
    if (t && !isVoid(t) && !isComplete(t))
        error(exprStmt.expr->getLine(), exprStmt.expr->getCol(),
              "expression statement has incomplete type " + t->toString() + ".");
}
