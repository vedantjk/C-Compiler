#pragma once
#include "../ast/AST.h"
#include "../support/RTTI.h"
#include "../symboltable/SymbolTable.h"
#include "../types/TypeQueries.h"
#include "../utils/diagnostic.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cc::sema
{

inline bool isArithmeticOp(const std::string &op)
{
    return op == "+" || op == "-" || op == "*" || op == "/" || op == "%";
}

inline bool isComparisonOp(const std::string &op)
{
    return op == "<" || op == ">" || op == "<=" || op == ">=" || op == "==" || op == "!=";
}

inline bool isLogicalOp(const std::string &op) { return op == "||" || op == "&&"; }

inline bool isBitwiseOp(const std::string &op)
{
    return op == "&" || op == "|" || op == "^" || op == "<<" || op == ">>";
}

inline bool isComma(const std::string &op) { return op == ","; }

// Common type of two arithmetic operands (callers gate on isInteger), i.e. the
// usual arithmetic conversions. Same signedness: the wider type wins. Mixed
// signedness: the unsigned type wins unless the signed type is strictly wider
// (a wider signed type represents all the unsigned values, so long + unsigned
// int -> long).
inline std::shared_ptr<types::Type> getCommonType(const std::shared_ptr<types::Type> &aIn,
                                                  const std::shared_ptr<types::Type> &bIn)
{
    // Integer promotion: a character operand acts as int in arithmetic, so the
    // common type is computed over the promoted types (char + char -> int).
    const std::shared_ptr<types::Type> a =
        types::isCharacter(aIn) ? types::IntType::getInstance() : aIn;
    const std::shared_ptr<types::Type> b =
        types::isCharacter(bIn) ? types::IntType::getInstance() : bIn;

    if (a->equals(*b))
        return a;

    if (types::isDouble(a) || types::isDouble(b))
    {
        return types::DoubleType::getInstance();
    }

    const int sizeA = types::typeSize(a), sizeB = types::typeSize(b);
    if (types::isUnsigned(a) == types::isUnsigned(b))
        return sizeA >= sizeB ? a : b;

    const auto &uns = types::isUnsigned(a) ? a : b;
    const auto &sgn = types::isUnsigned(a) ? b : a;
    const int unsSize = types::isUnsigned(a) ? sizeA : sizeB;
    const int sgnSize = types::isUnsigned(a) ? sizeB : sizeA;
    return sgnSize > unsSize ? sgn : uns;
}

// Reduce a folded constant (held in a 64-bit bit-bucket) to the value an object
// of the given type actually stores: 4-byte types keep their low 32 bits (signed
// or unsigned), char its low 8, 8-byte types keep all 64.
inline long long reduceToType(long long v, const std::shared_ptr<types::Type> &t)
{
    switch (t->getKind())
    {
    case types::TypeKind::Int:
        return static_cast<int>(v);
    case types::TypeKind::UInt:
        return static_cast<unsigned int>(v);
    case types::TypeKind::Char:
    case types::TypeKind::SChar:
        return static_cast<signed char>(v);
    case types::TypeKind::UChar:
        return static_cast<unsigned char>(v);
    default:
        return v;
    }
}

class SemanticAnalyzer
{
    SymbolTable symbolTable;
    diag::DiagnosticEngine &diag;
    types::TypeContext &typeCtx_;
    std::shared_ptr<types::Type> currentReturnType;
    std::shared_ptr<const std::string> currentFile;
    int loopLabel = 0;
    int labelCounter = 0;
    int structCounter = 0;

    bool isComplete(const std::shared_ptr<types::Type> &t) const
    {
        return types::isComplete(t, typeCtx_);
    }
    long long sizeOfType(const std::shared_ptr<types::Type> &t) const
    {
        return types::sizeOfType(t, typeCtx_);
    }
    int typeAlignOf(const std::shared_ptr<types::Type> &t) const
    {
        return types::typeAlignOf(t, typeCtx_);
    }
    const types::StructLayout *findStructLayout(const std::string &tag) const
    {
        return typeCtx_.findStructLayout(tag);
    }
    const types::StructLayout *structLayoutOf(const std::shared_ptr<types::Type> &t) const
    {
        return typeCtx_.structLayoutOf(t);
    }

  public:
    SemanticAnalyzer(diag::DiagnosticEngine &diag, types::TypeContext &typeCtx)
        : diag(diag), typeCtx_(typeCtx)
    {
    }

    void error(int line, int col, const std::string &msg);

    void check(const std::string &name, const std::shared_ptr<Symbol> &symbol, const Kind kind,
               const int line, const int col, ast::ASTNode &node);

    void declareFunction(ast::Function &node, const std::shared_ptr<types::FunctionType> &fnType);

    bool isNullPointerConstant(const ast::Expression *e);

    // Reconcile an already-analyzed rvalue to `target` by wrapping it in a
    // synthesized CastExpr when the types differ. The new node is pre-typed and is
    // NOT re-run through analyzeExpr. Codegen later lowers these into the actual
    // sign-extend / truncate.
    std::unique_ptr<ast::Expression> convertTo(std::unique_ptr<ast::Expression> e,
                                               const std::shared_ptr<types::Type> &target);

    // Integer promotion of a single operand: a character-typed rvalue is promoted
    // to int in place (e.g. unary `-`/`~` and shift left operands operate on the
    // promoted value, so `-uc` is int -1 rather than wrapping in unsigned char).
    void promote(std::unique_ptr<ast::Expression> &e);

    // C's assignment conversions, shared by `=`, initializers, `return`, and call
    // arguments: an rvalue is assignable to a target when the types are equal, both
    // are arithmetic, or the target is a pointer and the rvalue is a null pointer
    // constant. Notably int<->pointer, double<->pointer, and mismatched pointer
    // types are NOT assignable. (Array-to-pointer decay is handled separately by
    // callers via canDecayTo.)
    bool isAssignmentCompatible(const std::shared_ptr<types::Type> &target,
                                const ast::Expression *rhs);

    // Validate an assignment-style conversion and, when valid, return the rvalue
    // converted to the target type (arithmetic conversion or null-constant ->
    // pointer). On a type mismatch, report an error and return the rvalue as-is.
    std::unique_ptr<ast::Expression> convertByAssignment(std::unique_ptr<ast::Expression> e,
                                                         const std::shared_ptr<types::Type> &target,
                                                         int line, int col);

    // Array-to-pointer decay: in any value context an array becomes a pointer to
    // its first element. We synthesize &arr typed as pointer-to-element (same
    // address, scalar type) so the rest of the pipeline reuses the address-of
    // path. Non-array expressions pass through unchanged.
    std::unique_ptr<ast::Expression> decayArray(std::unique_ptr<ast::Expression> e);

    // analyzeExpr followed by array-to-pointer decay, for sub-expressions used as
    // rvalues. Contexts that need the array itself (operands of `&`, `sizeof`, and
    // the target of an assignment) call analyzeExpr directly instead.
    void analyzeAndDecay(std::unique_ptr<ast::Expression> &slot);

    // A parameter declared with array type is adjusted to a pointer to its element
    // type (the outermost dimension is dropped). Applied before the function type
    // is built so that declarations differing only in that dimension still match.
    std::shared_ptr<types::Type> adjustParamType(const std::shared_ptr<types::Type> &t);

    // Reject array types whose element is incomplete, anywhere in a declared type.
    // The element of an array must have a known size, so void[3] is illegal — and
    // so are the nested forms void[3][4] and void(*)[3] reached through pointers,
    // arrays, and function parameter/return types. An unsized outermost dimension
    // (`int a[]`, `int f(int m[])`) is legal — it decays to a pointer — but an
    // omitted *inner* dimension (`int m[][]`) is not, because the element type
    // int[] then has no known extent.
    void validateType(const std::shared_ptr<types::Type> &t, int line, int col);

    // A parameter is validated against its declared type, before array-to-pointer
    // adjustment: a void parameter is meaningless, and an array parameter's
    // element type must be complete (void foo[3] adjusts to void * but is still
    // illegal because the pre-adjustment element type is incomplete).
    void validateParam(const ast::Parameter &param);

    // Rewrite every struct tag occurring in a used type to its resolved (mangled)
    // name, so that shadowed same-named structs stay distinct in the layout table
    // and downstream. A source tag (one with no '.') must already be in scope;
    // an unresolvable reference is a use of an undeclared struct type. The '.' in
    // a mangled name marks an already-resolved tag, making this idempotent.
    void resolveTags(const std::shared_ptr<types::Type> &t, int line, int col);

    size_t decodedLength(const std::string &s);

    void analyzeExpr(ast::Expression &expr);

    void analyzeFunctionCallExpr(ast::FunctionCallExpr &expr);

    void analyzeExprStmt(ast::ExprStmt &exprStmt);

    void analyzeStructDecl(ast::StructDecl &structDecl);

    bool returnsAlways(const ast::Statement *stmt);

    // Linkage from scope + storage class, with the extern-follows-prior rule:
    // an `extern` declaration takes the linkage of a prior *linked* declaration,
    // else external. File-scope plain → external; file-scope static → internal;
    // block-scope plain/static → no linkage.
    Linkage computeLinkage(std::optional<ast::StorageClass> sc, bool fileScope,
                           const std::shared_ptr<Symbol> &prior);

    bool evalConstDouble(const ast::Expression *e, double &out);

    // Fold an integer constant expression. Returns false for anything with a
    // runtime value (variable reads, calls, non-constant operands).
    bool evalConstInt(const ast::Expression *e, long long &out);

    // Fold a static-duration *object designator* — the base of a member access
    // or an array subscript — into (label, byte offset). Accepts static
    // variables of any type, nested members (`&s.inner.m`), and subscripts
    // into static arrays (`&arr[i].m`). A pointer variable's *value* is not
    // known at translation time and automatic objects have no label, so
    // neither folds; callers only reach this from validated member/subscript
    // bases.
    bool foldStaticObjectAddr(const ast::Expression *e, std::string &label, long long &offset);

    // Fold a static *address constant* — an expression whose value is the
    // address of a static-duration object, known at translation time — into
    // (label, byte offset): `&obj`, a decayed array designator, `&a[i]`,
    // `&s.m`, `addr ± constant`, and pointer-to-pointer casts of those.
    // Everything else (automatic objects, pointer-variable values, runtime
    // expressions) folds to false, keeping non-constant static initializers
    // rejected.
    bool foldStaticAddr(const ast::Expression *e, std::string &label, long long &offset);

    // Is `e` a valid initializer for a static-duration object? Integer constant
    // expressions, string literals, null, static address constants (&var, decayed
    // arrays, &a[i], &s.m, addr ± constant, pointer casts), and constant
    // brace lists qualify; anything with a runtime value does not.
    bool isConstantInitializer(const ast::Expression *e);

    // Declare a variable with linkage/duration handling. Merges linked
    // redeclarations (file-scope vars, block-scope extern) into one symbol and
    // rejects conflicts; no-linkage locals follow the ordinary redeclaration rule.
    // Are two array/object types compatible, treating an unsized outermost
    // dimension (`T[]`) as compatible with any sized one (`T[N]`) when their
    // inner element types match (C89 6.7.5.3: an array type is also compatible
    // with one lacking the outermost bound). Conflicting complete sizes
    // (T[3] vs T[4]) stay incompatible via ArrayType::equals.
    static bool arrayTypesCompatible(const std::shared_ptr<types::Type> &a,
                                     const std::shared_ptr<types::Type> &b);

    void declareVariable(ast::VarDecl &var, bool fileScope, std::optional<ast::StorageClass> sc,
                         bool hasInit);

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
    bool consumeSubobject(const std::shared_ptr<types::Type> &subT,
                          std::vector<std::unique_ptr<ast::Expression>> &elements, size_t &idx,
                          int line, int col, std::unique_ptr<ast::Expression> &out);

    // Fill the aggregate `aggT` from `elements` starting at cursor `idx`,
    // advancing it. A complete array consumes up to its length, an incomplete
    // array consumes whatever remains, a struct consumes its members. Returns
    // the canonical nested InitExpr (null after reporting an error).
    std::unique_ptr<ast::Expression>
    consumeAggregateFromCursor(const std::shared_ptr<types::Type> &aggT,
                               std::vector<std::unique_ptr<ast::Expression>> &elements, size_t &idx,
                               int line, int col);

    // Normalize a braced list (already split into `elements`) against the
    // target type, applying C89 3.5.7 brace-elision rules. Returns the
    // canonical nested InitExpr for an aggregate target, the unwrapped element
    // for a single-element list wrapping a scalar, or the string literal
    // itself for `{"str"}` against a 1D char array. Null after reporting.
    std::unique_ptr<ast::Expression>
    normalizeBraced(const std::shared_ptr<types::Type> &targetType,
                    std::vector<std::unique_ptr<ast::Expression>> &elements, int line, int col);

    // Check an initializer against its target type. A braced list is first
    // normalized against the target (brace-elision rules, C89 3.5.7) into a
    // canonical nested InitExpr mirroring the target; each child is then
    // recursively checked against its (sub-)object type. Leaf expressions are
    // decayed/converted to their (sub-)object type. Static initializers are
    // validated but not materialized (their constants are folded separately
    // for the data section). `alreadyNormalized` marks an initializer that was
    // already normalized against this target by deduceUnsizedArrayInit.
    void checkInitializer(const std::shared_ptr<types::Type> &targetType,
                          std::unique_ptr<ast::Expression> &init, bool isStatic, int line, int col,
                          bool alreadyNormalized = false); // Fold a constant static initializer
                                                           // into its flat data image. Brace lists
    // recurse into element offsets and append a trailing Zero for any uninitialized
    // tail; scalar leaves are converted to the (sub-)object type.
    void buildStaticInits(const std::shared_ptr<types::Type> &targetType,
                          const ast::Expression *init, std::vector<types::StaticInit> &out);

    // Deduce the outer length of an unsized array `var.type` (an ArrayType with
    // std::nullopt size) from its initializer, rewriting the initializer into
    // the canonical nested shape for the now-complete type. Returns false
    // (having reported) when the type or initializer is invalid.
    bool deduceUnsizedArrayInit(ast::VarDecl &variable);

    void analyzeVarDecl(ast::VarDecl &variable);

    void analyzeDeclareStmt(ast::DeclareStmt &stmt);

    void analyzeReturnStmt(ast::ReturnStmt &stmt);

    void analyzeIfStmt(ast::IfStmt &ifStmt);

    void analyzeWhileStmt(ast::WhileStmt &whileStmt);

    void analyzeDoWhileStmt(ast::DoWhileStmt &doWhileStmt);

    void analyzeForStmt(ast::ForStmt &forStmt);

    void analyzeBreakContinueStmt(ast::Statement &stmt);

    void analyzeFunctionDeclStmt(ast::FunctionDeclStmt &stmt);

    void analyzeStatements(ast::BlockStmt &blockStmt);

    void analyzeFunction(ast::Function &node);

    void validate(ast::Program &program);
};

} // namespace cc::sema
