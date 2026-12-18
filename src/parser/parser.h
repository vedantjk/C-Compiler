#pragma once

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <memory>
#include <optional>
#include <stdexcept>
#include <unordered_map>
#include <utility>
#include <vector>

#include "../ast/ASTNodes/Program.h"
#include "../ast/Expressions/AssignExpr.h"
#include "../ast/Expressions/BinaryExpr.h"
#include "../ast/Expressions/CastExpr.h"
#include "../ast/Expressions/FloatingLiterals.h"
#include "../ast/Expressions/FunctionCallExpr.h"
#include "../ast/Expressions/InitExpr.h"
#include "../ast/Expressions/IntLiterals.h"
#include "../ast/Expressions/MemberExpr.h"
#include "../ast/Expressions/SizeOfExpr.h"
#include "../ast/Expressions/StringLiterals.h"
#include "../ast/Expressions/SubscriptExpr.h"
#include "../ast/Expressions/TernaryExpr.h"
#include "../ast/Expressions/UnaryExpr.h"
#include "../ast/Expressions/VariableExpr.h"
#include "../ast/Statements/BreakStmt.h"
#include "../ast/Statements/ContinueStmt.h"
#include "../ast/Statements/DeclareStmt.h"
#include "../ast/Statements/DoWhileStmt.h"
#include "../ast/Statements/ExprStmt.h"
#include "../ast/Statements/ForStmt.h"
#include "../ast/Statements/FunctionDeclStmt.h"
#include "../ast/Statements/IfStmt.h"
#include "../ast/Statements/ReturnStmt.h"
#include "../ast/Statements/WhileStmt.h"
#include "../ast/StorageClass.h"
#include "../ast/TopLevelNodes/Function.h"
#include "../ast/TopLevelNodes/StructDecl.h"
#include "../lexer/token.h"
#include "../support/RTTI.h"
#include "../utils/diagnostic.h"

// The result of resolving a declarator against a base type: the declared name,
// the fully-derived type, and (for function declarators) the parameter list.
struct Declarator
{
    std::shared_ptr<Type> type;
    std::string name;
    int line;
    int col;
    std::vector<Parameter> params;
};

// ============================================================
// Declarator grammar tree
//
// A declarator is parsed into this small recursive tree first, then resolved
// against a base type by processDeclarator(). Parsing the shape separately from
// resolving the type is what makes parenthesized declarators work: in
// `int (*p)[10]` the grouping puts the pointer closer to the leaf than the array
// suffix, so p comes out as "pointer to array" rather than "array of pointer".
// An IdentDeclarator with an empty name is an abstract declarator (casts/sizeof,
// and unnamed parameters).
// ============================================================
struct DeclaratorNode
{
    virtual ~DeclaratorNode() = default;
};

struct IdentDeclarator : DeclaratorNode
{
    std::string name;
    int line = -1;
    int col = -1;
    IdentDeclarator() = default;
    IdentDeclarator(std::string name_, int line_, int col_)
        : name(std::move(name_)), line(line_), col(col_)
    {
    }
};

struct PointerDeclarator : DeclaratorNode
{
    std::shared_ptr<DeclaratorNode> inner;
    explicit PointerDeclarator(std::shared_ptr<DeclaratorNode> inner_) : inner(std::move(inner_)) {}
};

struct ArrayDeclarator : DeclaratorNode
{
    std::shared_ptr<DeclaratorNode> inner;
    // The dimension count, or std::nullopt for an unsized array (`int a[]`).
    std::optional<size_t> size;
    ArrayDeclarator(std::shared_ptr<DeclaratorNode> inner_, std::optional<size_t> size_)
        : inner(std::move(inner_)), size(size_)
    {
    }
};

// A parameter as it appears inside a function declarator: its own base type plus
// its (possibly abstract) declarator, resolved later by processDeclarator().
struct ParamInfo
{
    std::shared_ptr<Type> baseType;
    std::shared_ptr<DeclaratorNode> declarator;
    int line;
    int col;
};

struct FunDeclarator : DeclaratorNode
{
    std::vector<ParamInfo> params;
    bool variadic;
    std::shared_ptr<DeclaratorNode> inner;
    FunDeclarator(std::vector<ParamInfo> params_, bool variadic_,
                  std::shared_ptr<DeclaratorNode> inner_)
        : params(std::move(params_)), variadic(variadic_), inner(std::move(inner_))
    {
    }
};

// Internal exception used only to unwind deep parse recursion on error.
// Never escapes the Parser — caught at the two recovery boundaries.
struct ParseError
{
};

class Parser
{
    inline static const std::unordered_map<TokenType, int> precedenceLevel = {
        {OR_OP, 1},     {AND_OP, 2},  {PIPE, 3},      {CARET, 4},        {AMPERSAND, 5},
        {EQ_OP, 6},     {NE_OP, 6},   {LESS_THAN, 7}, {GREATER_THAN, 7}, {LE_OP, 7},
        {GE_OP, 7},     {LEFT_OP, 8}, {RIGHT_OP, 8},  {PLUS, 9},         {MINUS, 9},
        {ASTERISK, 10}, {SLASH, 10},  {PERCENT, 10}};
    std::vector<Token> tokens;
    int cur_token = 0;
    Diagnostic::DiagnosticEngine &diagnosticEngine;

  public:
    Parser(std::vector<Token> tokens_, Diagnostic::DiagnosticEngine &eng)
        : tokens(std::move(tokens_)), diagnosticEngine(eng)
    {
    }

    // ============================================================
    // Cursor helpers — peek, consume, expect
    // ============================================================

    TokenType peek();

    TokenType peekNext();

    Token consume();

    // The token the cursor is on, clamped to the last token so error reporting at
    // end-of-input still has a position to point at.
    const Token &curToken() const;

    // ============================================================
    // Error reporting — every parse error funnels through here so the
    // "line L, col C: message" format stays consistent.
    // Reports via the diagnostic engine then throws ParseError to unwind;
    // caught at the two recovery boundaries in ParseProgram/parseBlockStmt.
    // ============================================================

    [[noreturn]] void error(int line, int col, const std::string &message);

    [[noreturn]] void errorAt(const Token &tok, const std::string &message);

    [[noreturn]] void error(const std::string &message);

    Token expect(TokenType type);

    // ============================================================
    // Panic-mode recovery — advance to a safe resync point.
    // Always consumes at least one token to guarantee progress.
    // Stops when:
    //   - The just-consumed token was ';'  (end of a statement)
    //   - The current token starts a new statement/declaration
    //   - EOF
    // ============================================================
    void synchronize();

    // ============================================================
    // Predicate helpers — type starts and operator categories
    // ============================================================

    static bool isTypeStart(const TokenType t);

    static bool isStorageClassSpecifier(const TokenType t);

    // A declaration can begin with either a type specifier or a storage class,
    // since C lets them appear in any order (`static int` or `int static`).
    static bool isDeclSpecifierStart(const TokenType t);

    bool isUnaryOp(TokenType type);

    bool isBinaryOp(TokenType type);

    bool isAssignmentOp(TokenType type);

    // A CONSTANT token whose lexeme opens with a single quote is a character
    // constant ('a', '\n', ...) rather than a numeric constant.
    static bool isCharConstantLexeme(const std::string &lex);

    // Decode a character-constant lexeme (quotes included) to its value. A
    // character constant has type int, and plain char is signed on this target,
    // so the byte is sign-extended (e.g. '\xff' would be -1).
    static int decodeCharConstant(const std::string &lex);

    // ============================================================
    // Type / declarator parsing — base types and declarator chains
    // ============================================================

    // Map the distinct type-specifier tokens gathered for one declaration to the
    // Type they denote, or throw on an illegal combination. Duplicates are already
    // rejected by the caller, so each key appears at most once. `structName` holds
    // the tag token when a `struct` specifier is present; line/col locate the run.
    std::shared_ptr<Type> typeFromSpecifiers(const std::unordered_map<TokenType, Token> &specs,
                                             const std::optional<Token> &structName, int line,
                                             int col);

    // A run of declaration specifiers resolved to a base type plus optional storage
    // class, with the position of the first specifier token.
    struct Specifiers
    {
        std::shared_ptr<Type> type;
        std::optional<StorageClass> storageClass;
        int line;
        int col;
    };

    // Gather a run of type-specifier keywords (in any order), plus storage classes
    // when allowStorageClass is set, and resolve them to a single base type.
    Specifiers parseSpecifiers(bool allowStorageClass);

    // Used wherever a type name appears without a storage class: casts, sizeof,
    // parameters, struct fields.
    std::tuple<std::shared_ptr<Type>, int, int> parseBaseType();

    // Declaration-specifiers: a base type plus an optional storage class, in any
    // order (`static int` / `int static`).
    std::tuple<std::shared_ptr<Type>, std::optional<StorageClass>, int, int> parseDeclSpecifiers();

    // declarator = "*" declarator | direct-declarator
    std::shared_ptr<DeclaratorNode> parseDeclarator(bool allowAbstract);

    // direct-declarator = simple-declarator [ param-list | "[" const "]" ... ]
    std::shared_ptr<DeclaratorNode> parseDirectDeclarator(bool allowAbstract);

    // simple-declarator = identifier | "(" declarator ")"
    // A "(" only opens a grouping when what follows can start a declarator (*, (,
    // or a name); otherwise it belongs to a function param list handled above. In
    // an abstract declarator the grouped declarator may itself start with "[" (an
    // abstract array, e.g. the "([3][4])" in "double (*([3][4]))[2]"), which no
    // parameter list can, so "[" also opens a grouping there.
    std::shared_ptr<DeclaratorNode> parseSimpleDeclarator(bool allowAbstract);

    // param-list = "(" [ "void" | param { "," param } [ "," "..." ] ] ")"
    std::pair<std::vector<ParamInfo>, bool> parseParamList();

    // Resolve a declarator tree against a base type, deriving outermost-first so
    // the type reads from the leaf out (the natural C declarator reading).
    Declarator processDeclarator(const std::shared_ptr<DeclaratorNode> &node,
                                 const std::shared_ptr<Type> &baseType);

    std::shared_ptr<Type> parseAbstractDeclarator(std::shared_ptr<Type> base);

    // ============================================================
    // Expression parsing — top-down (entry first, leaves last)
    // ============================================================

    std::unique_ptr<Expression> parseExpression();

    std::unique_ptr<Expression> parseAssignment();

    std::unique_ptr<Expression> parseTernaryExpression();

    std::unique_ptr<Expression> parseBinaryExpression(int minPrecedence = 0);

    std::unique_ptr<Expression> parseUnary();

    std::unique_ptr<Expression> parseFactor();

    std::unique_ptr<FunctionCallExpr>
    parseFunctionCallExpr(std::unique_ptr<VariableExpr> functionName);

    std::unique_ptr<Expression> parseInitializers();

    // ============================================================
    // Statement parsing — declarations, control flow, and blocks
    // ============================================================

    std::unique_ptr<ExprStmt> parseExprStatement(bool semiColon = true);

    // A run of comma-separated declarators sharing one base type, resolving to
    // either a single function declaration/definition or a list of variables.
    struct DeclList
    {
        bool isFunction = false;
        std::unique_ptr<Function> function;
        std::vector<std::unique_ptr<VarDecl>> variables;
    };

    DeclList parseDeclarationList(const std::shared_ptr<Type> &baseType, bool global,
                                  std::optional<StorageClass> storageClass, int line, int col);

    std::unique_ptr<DeclareStmt>
    parseDeclareStmt(std::shared_ptr<Type> &type, int line, int col,
                     std::optional<StorageClass> storageClass = std::nullopt);

    // A control-flow body: a brace-delimited block, or a single statement wrapped
    // in a synthetic one-statement block so the body's type stays BlockStmt and SA /
    // codegen need no changes. A declaration is not a statement here, so a brace-less
    // `if (x) int y;` still falls through to an expression-statement error, as C requires.
    std::unique_ptr<BlockStmt> parseRequiredBlock(const char *context);

    std::unique_ptr<ReturnStmt> parseReturnStmt();

    std::unique_ptr<IfStmt> parseIfStmt();

    std::unique_ptr<WhileStmt> parseWhileStmt();

    std::unique_ptr<DoWhileStmt> parseDoWhileStmt();

    std::unique_ptr<ForStmt> parseForStmt();

    std::unique_ptr<BreakStmt> parseBreakStmt();

    std::unique_ptr<ContinueStmt> parseContinueStmt();

    // Parse a single statement (not a declaration). Returns null for an empty
    // statement (`;`). Shared by parseBlockStmt and the brace-less control-flow
    // bodies in parseRequiredBlock.
    std::unique_ptr<Statement> parseStatement();

    std::unique_ptr<BlockStmt> parseBlockStmt();

    // ============================================================
    // Top-level / program — parameters, functions, structs, entry
    // ============================================================

    // A forward declaration `struct s;` introduces an incomplete tag with no body.
    // Only valid for a struct specifier; `int;` and friends stay declarator errors.
    std::unique_ptr<StructDecl> parseStructForwardDecl(const std::shared_ptr<Type> &structType,
                                                       int line, int col);

    // True when a run of specifiers resolved to a bare struct tag terminated by `;`,
    // i.e. a forward declaration rather than a definition or an object declaration.
    bool atStructForwardDecl(const std::shared_ptr<Type> &type);

    std::unique_ptr<StructDecl> parseStructDecl(const std::shared_ptr<Type> &structType, int line,
                                                int col);

    std::unique_ptr<Program> ParseProgram();
};
