#pragma once
#include "../ast/AST.h"
#include "../support/RTTI.h"
#include "../symboltable/SymbolTable.h"
#include "../tacky/ast/ASTNodes/TackyProgram.h"
#include "../tacky/ast/TopLevelNodes/TackyFunction.h"
#include "../tacky/instructions/instructions.h"
#include "../tacky/instructions/val.h"
#include "../types/TypeQueries.h"
#include "ast/TopLevelNodes/TackyStaticVariable.h"

#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

namespace cc::tacky
{

class TackyDriver
{
    const types::TypeContext &typeCtx_;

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

    ConstantType returnConstantType(const std::shared_ptr<types::Type> &literalType);

    static bool isUnsignedType(const std::shared_ptr<types::Type> &t);

    static bool isPtrType(const std::shared_ptr<types::Type> &t);

    // Element size a pointer steps by: the size of what it points to.
    long long pointeeSize(const std::shared_ptr<types::Type> &ptrType) const;

    // Record an aggregate local so codegen can size its stack slot. Arrays carry
    // size and natural alignment (backends apply any ABI array alignment rule);
    // structs carry their resolved tag for ABI classification.
    void recordArrayObject(const std::string &name, const std::shared_ptr<types::Type> &t);

    static bool isStructType(const std::shared_ptr<types::Type> &t);

  public:
    explicit TackyDriver(const types::TypeContext &typeCtx) : typeCtx_(typeCtx) {}

    std::unordered_map<std::string, int> tempCounters;
    std::set<sema::Symbol *> seenVarDecls;

    // The object-fact table that feeds self-typed values. Keyed by unique name and
    // populated as objects, parameters, and statics are discovered; stampedVar() copies
    // these onto every TackyVar so codegen reads object info off the operands — no
    // side-maps cross the TACKY->codegen boundary.
    struct VarInfo
    {
        bool isStatic = false;
        long long objSize = 0;
        int objAlign = 0;
        std::string structTag; // non-empty => struct
    };
    std::unordered_map<std::string, VarInfo> varInfo;

    // Anonymous read-only constants for string literals used as values. Each gets a
    // label, its decoded bytes, and an alignment; emitted as null-terminated data.
    struct StringConstant
    {
        std::string label;
        std::string bytes;
        int align;
    };
    std::vector<StringConstant> stringConstants;
    int stringCounter = 0;

    std::string makeTemp(const std::string &&name);

    // Intern a string literal as a static constant and return a value referring to
    // that object (by label). Taking its address (`&`/decay) yields a char*.
    // Intern raw bytes as an anonymous null-terminated string constant and return
    // its label. Shared by string-literal values and static `char *` initializers.
    std::string internBytes(const std::string &bytes);

    TackyVal internStringLiteral(const ast::StringLiterals *s);

    // Element address ptrExpr +/- index*elementSize, the shared core of pointer
    // arithmetic and subscripting. Returns a POINTER-typed value.
    TackyVal scaledPointerAdd(const ast::Expression *ptrExpr, const ast::Expression *idxExpr,
                              bool subtract, int line, int col,
                              std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // The address of a subscript a[i] == *(a + i): one operand is a pointer
    // (after decay), the other an integer, in either order.
    TackyVal subscriptAddress(const ast::SubscriptExpr *sub,
                              std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    ExpResult processLvalue(const ast::Expression *e,
                            std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    static std::string structTagOf(const std::shared_ptr<types::Type> &t);

    // Address (a POINTER value) of any lvalue, exactly as the unary `&` operator
    // computes it: a dereferenced lvalue yields the pointer itself, anything else
    // is taken with GetAddress.
    TackyVal addressOf(const ast::Expression *e,
                       std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // base + off as a POINTER value; off 0 returns base unchanged.
    TackyVal ptrPlus(TackyVal base, long long off, int line, int col,
                     std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // Address of named object `name` at byte `offset`, as a POINTER value.
    TackyVal namedObjectAddress(const std::string &name, long long offset, int line, int col,
                                std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // Address (POINTER value) of the member `e.field` / `e->field`. For `->` the
    // base is the pointer operand; for `.` it is the address of the struct lvalue.
    TackyVal memberAddress(const ast::MemberExpr *e,
                           std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // Copy `size` bytes from the object at `srcAddr` to the object at `dstAddr`,
    // in 8/4/1-byte chunks (a struct's size is always a multiple of its alignment,
    // so this never reads past either object — important for page-boundary tests).
    void emitStructCopy(const TackyVal &dstAddr, const TackyVal &srcAddr, long long size, int line,
                        int col, std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // Materialize a struct-typed value into a named struct object and return that
    // object's name. A plain variable is already such an object; anything else is
    // copied into a fresh temporary.
    std::string freshStructTemp(const std::shared_ptr<types::Type> &type);

    std::string structValueObject(const ast::Expression *e,
                                  std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // Address (POINTER value) of a struct-typed expression's storage. Lvalues give
    // their storage address directly; an assignment performs its copy and yields
    // the destination; a ternary selects a branch into a temporary; any other
    // rvalue (e.g. a struct-returning call) is materialized into a temporary.
    TackyVal aggregateAddress(const ast::Expression *e,
                              std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processFloatingLiteral(const ast::FloatingLiterals *floatLiteral);

    TackyVal processIntLiteral(const ast::IntLiterals *intLiteral);

    // The +/-1 step for ++/--: for a pointer it's the (byte) element size as a
    // long; for a double it's 1.0; otherwise 1 of the value's own type.
    TackyVal incrementStep(const std::shared_ptr<types::Type> &type);

    TackyVal
    processIncrementDecrement(const ast::UnaryExpr *unaryExpr,
                              std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processUnaryExpr(const ast::UnaryExpr *unaryExpr,
                              std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processLogicalAnd(const ast::BinaryExpr *binaryExpr,
                               std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processLogicalOr(const ast::BinaryExpr *binaryExpr,
                              std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // Maps an operator spelling to its BinaryOp. Handles plain operators, their
    // compound-assignment forms (e.g. "+=" → Add), and relational operators.
    static BinaryOp stringToBinaryOp(const std::string &op);

    TackyVal processPointerArithmetic(const ast::BinaryExpr *binaryExpr, bool lPtr, bool rPtr,
                                      std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processBinaryExpr(const ast::BinaryExpr *binaryExpr,
                               std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // Build a TackyVar self-typed from the varInfo table: every value naming a
    // static or aggregate object carries its own isStatic/objSize/objAlign/structTag,
    // so codegen needs no side-maps. varInfo for `name` is populated before any value
    // referencing it is created (object decl, param entry, or the static pre-scan).
    TackyVar stampedVar(const std::string &name, const ConstantType ct);

    TackyVal processVariableExpr(const ast::VariableExpr *variableExpr,
                                 std::vector<std::unique_ptr<TackyInstruction>> & /*instructions*/);

    // For `ptr += n` / `ptr -= n` the integer is scaled by the element size, like
    // ordinary pointer arithmetic; for any other compound assignment the rhs is
    // used as-is.
    TackyVal compoundDelta(const std::shared_ptr<types::Type> &lhsType, const std::string &op,
                           const TackyVal &rhs, int line, int col,
                           std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processAssignExpr(const ast::AssignExpr *assignExpr,
                               std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processTernaryExpr(const ast::TernaryExpr *ternaryExpr,
                                std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processFunctionCallExpr(const ast::FunctionCallExpr *functionCallExpr,
                                     std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // Convert an already-computed value from srcType to dstType, emitting the
    // needed extend/truncate/SSE-conversion. Shared by explicit casts and the
    // promote-compute-truncate of character compound assignment.
    TackyVal convertValue(TackyVal result, const std::shared_ptr<types::Type> &srcType,
                          const std::shared_ptr<types::Type> &dstType, int line, int col,
                          std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processCastExpr(const ast::CastExpr *castExpr,
                             std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processExpression(const ast::Expression *expression,
                               std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    TackyVal processVarDecl(const ast::VarDecl &varDecl,
                            std::vector<std::unique_ptr<TackyInstruction>> & /*instructions*/);

    // Zero `nbytes` of object `dst` starting at `offset`, in quadword, longword,
    // then byte chunks (char arrays leave sub-4 tails). Every store self-types its
    // destination object from varInfo so codegen can size/align the object's slot.
    void emitZeroFill(const std::string &dst, long long offset, long long nbytes, int line, int col,
                      std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    // Lower an automatic-duration initializer into the object `dst` at `offset`.
    // Brace lists recurse into element offsets; a list shorter than the array
    // zero-fills the trailing elements. Scalar leaves store via CopyToOffset.
    void emitInitializer(const std::shared_ptr<types::Type> &targetType,
                         const ast::Expression *init, const std::string &dst, long long offset,
                         std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processReturnStmt(const ast::ReturnStmt &returnStmt,
                           std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processDeclareStmt(const ast::DeclareStmt &declareStmt,
                            std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processExprStmt(const ast::ExprStmt &exprStmt,
                         std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processIfStmt(const ast::IfStmt &ifStmt,
                       std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processBreakStmt(const ast::BreakStmt &breakStmt,
                          std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processContinueStmt(const ast::ContinueStmt &continueStmt,
                             std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processDoWhileStmt(const ast::DoWhileStmt &doWhileStmt,
                            std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processWhileStmt(const ast::WhileStmt &whileStmt,
                          std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processForStmt(const ast::ForStmt &forStmt,
                        std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processStatement(const ast::Statement &stmt,
                          std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    void processBlockStmt(const ast::BlockStmt &blockStmt,
                          std::vector<std::unique_ptr<TackyInstruction>> &instructions);

    std::unique_ptr<TackyFunction> processFunction(const ast::Function &functionNode);

    std::unique_ptr<TackyProgram> tacky(ast::Program &prog);
};

} // namespace cc::tacky
