#include "SemanticAnalyzer.h"

namespace cc::sema
{
using namespace cc::types;
using namespace cc::ast;
using namespace cc::diag;

namespace
{
struct FileScopeGuard
{
    std::shared_ptr<const std::string> &slot;
    std::shared_ptr<const std::string> prev;
    FileScopeGuard(std::shared_ptr<const std::string> &s,
                   const std::shared_ptr<const std::string> &f)
        : slot(s), prev(s)
    {
        if (f)
            slot = f;
    }
    ~FileScopeGuard() { slot = std::move(prev); }
};
} // namespace

void SemanticAnalyzer::error(int line, int col, const std::string &msg)
{
    diag.report(diag::DiagLevel::SEMANTIC, {line, col, currentFile ? *currentFile : std::string{}},
                msg);
}

void SemanticAnalyzer::check(const std::string &name, const std::shared_ptr<Symbol> &symbol,
                             const Kind kind, const int line, const int col, ASTNode &node)
{
    if (!symbolTable.insert(name, symbol, kind))
    {
        const auto existing = symbolTable.find(name, kind);
        error(line, col,
              std::string("redeclaration of ") + kindToString(kind) + " '" + name +
                  "'. Previous declaration (" + kindToString(existing->kind) + ") at line " +
                  std::to_string(existing->line) + ".");
        return;
    }
    node.symbol = symbol;
    symbol->node = &node;
}

void SemanticAnalyzer::declareFunction(Function &node, const std::shared_ptr<FunctionType> &fnType)
{
    const auto sc = node.storageClass;
    // Functions are TU-wide entities: reconcile against the one linkage-registry
    // symbol even when the declaration appears inside a block.
    auto g = symbolTable.findLinked(node.name);
    const bool gLinked = g && g->kind == Kind::FUNCTION && g->linkage != Linkage::None;
    // static → internal; extern/none → follows a prior linked decl, else external.
    const Linkage linkage = (sc == StorageClass::Static)
                                ? Linkage::Internal
                                : (gLinked ? g->linkage : Linkage::External);

    if (!g)
    {
        auto sym = std::make_shared<Symbol>(node.name, fnType, node.getLine(), node.getCol(),
                                            Kind::FUNCTION);
        sym->linkage = linkage;
        sym->defined = (node.statements != nullptr);
        symbolTable.insertLinked(node.name, sym);
        node.symbol = sym;
        sym->node = &node;
    }
    else if (g->kind != Kind::FUNCTION)
    {
        error(node.getLine(), node.getCol(),
              "'" + node.name + "' redeclared as different kind (" + kindToString(g->kind) +
                  " at line " + std::to_string(g->line) + ").");
        return;
    }
    else
    {
        if (!g->type->equals(*fnType))
        {
            error(node.getLine(), node.getCol(),
                  "conflicting types for '" + node.name + "' (was " + g->type->toString() +
                      ", now " + fnType->toString() + ").");
            return;
        }
        if (g->linkage != linkage)
        {
            error(node.getLine(), node.getCol(),
                  "conflicting linkage for '" + node.name + "' (previous declaration at line " +
                      std::to_string(g->line) + ").");
            return;
        }
        if (node.statements)
        {
            auto prevNode = dyn_cast<Function>(g->node);
            if (prevNode && prevNode->statements)
            {
                error(node.getLine(), node.getCol(),
                      "redefinition of '" + node.name + "' (previous definition at line " +
                          std::to_string(g->line) + ").");
                return;
            }
            g->node = &node; // this body is now the canonical decl
            g->defined = true;
        }
        node.symbol = g; // share the existing Symbol
    }

    // Make the function visible for name resolution in the current scope
    // (file scope for a top-level function, the block for a local prototype).
    auto same = symbolTable.findSameScope(node.name, Kind::FUNCTION);
    if (!same)
        symbolTable.bindCurrent(node.name, node.symbol, Kind::FUNCTION);
    else if (same->linkage == Linkage::None)
        error(node.getLine(), node.getCol(),
              "conflicting declaration of '" + node.name + "' (previous declaration at line " +
                  std::to_string(same->line) + ").");
}

void SemanticAnalyzer::analyzeStructDecl(StructDecl &structDecl)
{
    const std::string source = structDecl.name;
    auto existing = symbolTable.findSameScope(source, Kind::STRUCT_TAG);

    const auto mangle = [&]() { return source + "." + std::to_string(++structCounter); };
    const auto setResolvedName = [&](const std::string &unique)
    {
        structDecl.name = unique;
        if (auto st = dyn_pointer_cast<StructType>(structDecl.baseType))
            st->setName(unique);
    };

    // Forward declaration `struct s;`: introduce an incomplete tag in this
    // scope if none is present; otherwise it is a no-op (a tag already in this
    // scope, complete or not, keeps its meaning).
    if (!structDecl.isComplete)
    {
        if (!existing)
        {
            existing = std::make_shared<Symbol>(source, structDecl.baseType, structDecl.getLine(),
                                                structDecl.getCol(), Kind::STRUCT_TAG);
            symbolTable.insert(source, existing, Kind::STRUCT_TAG);
            existing->uniqueName = mangle();
            existing->node = &structDecl;
        }
        setResolvedName(existing->uniqueName);
        return;
    }

    // Definition `struct s { ... };`.
    std::shared_ptr<Symbol> sym;
    if (existing)
    {
        if (findStructLayout(existing->uniqueName))
        {
            error(structDecl.getLine(), structDecl.getCol(),
                  "redefinition of struct '" + source + "'.");
            return;
        }
        sym = existing; // completing a previously forward-declared tag
    }
    else
    {
        sym = std::make_shared<Symbol>(source, structDecl.baseType, structDecl.getLine(),
                                       structDecl.getCol(), Kind::STRUCT_TAG);
        symbolTable.insert(source, sym, Kind::STRUCT_TAG);
        sym->uniqueName = mangle();
        sym->node = &structDecl;
    }
    const std::string unique = sym->uniqueName;
    setResolvedName(unique);

    // The tag is now in scope (still incomplete), so a member that names this
    // very struct by value resolves to it and is caught below as an incomplete
    // member, while `struct s *` self-pointers resolve correctly.
    std::unordered_map<std::string, int> seen;
    StructLayout layout;
    long long offset = 0;
    int align = 1;
    bool ok = true;
    for (auto &f : structDecl.fields)
    {
        if (auto it = seen.find(f.name); it != seen.end())
        {
            error(f.line, f.column,
                  "redeclaration of struct field '" + f.name + "'. Previous declaration at line " +
                      std::to_string(it->second) + ".");
            ok = false;
            continue;
        }
        seen.emplace(f.name, f.line);

        resolveTags(f.type, f.line, f.column);
        if (dyn_pointer_cast<FunctionType>(f.type))
        {
            error(f.line, f.column, "struct member '" + f.name + "' cannot have function type.");
            ok = false;
            continue;
        }
        validateType(f.type, f.line, f.column);
        if (!isComplete(f.type))
        {
            error(f.line, f.column,
                  "struct member '" + f.name + "' has incomplete type " + f.type->toString() + ".");
            ok = false;
            continue;
        }

        const int a = typeAlignOf(f.type);
        offset = (offset + a - 1) / a * a;
        layout.members.push_back({f.name, f.type, static_cast<int>(offset)});
        offset += sizeOfType(f.type);
        if (a > align)
            align = a;
    }

    if (!ok)
        return; // don't register a half-built layout (which would read complete)

    layout.alignment = align;
    layout.size = static_cast<int>((offset + align - 1) / align * align);
    typeCtx_.defineStructLayout(unique, std::move(layout));
}

bool SemanticAnalyzer::returnsAlways(const Statement *stmt)
{
    if (!stmt)
        return false;
    if (isa<ReturnStmt>(stmt))
        return true;
    if (const auto *b = dyn_cast<BlockStmt>(stmt))
    {
        if (b->statements.empty())
            return false;
        return returnsAlways(b->statements.back().get());
    }
    if (const auto *i = dyn_cast<IfStmt>(stmt))
    {
        if (!i->elseBlock)
            return false;
        return returnsAlways(i->thenBlock.get()) && returnsAlways(i->elseBlock.get());
    }
    return false;
}

// Linkage from scope + storage class, with the extern-follows-prior rule:
// an `extern` declaration takes the linkage of a prior *linked* declaration,
// else external. File-scope plain → external; file-scope static → internal;
// block-scope plain/static → no linkage.
Linkage SemanticAnalyzer::computeLinkage(std::optional<StorageClass> sc, bool fileScope,
                                         const std::shared_ptr<Symbol> &prior)
{
    const bool priorLinked = prior && prior->linkage != Linkage::None;
    if (fileScope)
    {
        if (sc == StorageClass::Static)
            return Linkage::Internal;
        if (sc == StorageClass::Extern)
            return priorLinked ? prior->linkage : Linkage::External;
        return Linkage::External;
    }
    if (sc == StorageClass::Extern)
        return priorLinked ? prior->linkage : Linkage::External;
    return Linkage::None;
}

// Declare a variable with linkage/duration handling. Merges linked
// redeclarations (file-scope vars, block-scope extern) into one symbol and
// rejects conflicts; no-linkage locals follow the ordinary redeclaration rule.
// Are two array/object types compatible, treating an unsized outermost
// dimension (`T[]`) as compatible with any sized one (`T[N]`) when their
// inner element types match (C89 6.7.5.3: an array type is also compatible
// with one lacking the outermost bound). Conflicting complete sizes
// (T[3] vs T[4]) stay incompatible via ArrayType::equals.
bool SemanticAnalyzer::arrayTypesCompatible(const std::shared_ptr<Type> &a,
                                            const std::shared_ptr<Type> &b)
{
    if (a->equals(*b))
        return true;
    auto aArr = dyn_pointer_cast<ArrayType>(a);
    auto bArr = dyn_pointer_cast<ArrayType>(b);
    if (aArr && bArr && (aArr->isIncomplete() || bArr->isIncomplete()))
        return aArr->getInner()->equals(*bArr->getInner());
    return false;
}

void SemanticAnalyzer::declareVariable(VarDecl &var, bool fileScope, std::optional<StorageClass> sc,
                                       bool hasInit)
{
    const std::string &name = var.name;
    resolveTags(var.type, var.getLine(), var.getCol());
    // A defined object must have a complete type: no void variables, no
    // incomplete structs, and no arrays of incomplete element type (including
    // nested under pointers). A pure `extern` declaration may be incomplete.
    if (isVoid(var.type))
        error(var.getLine(), var.getCol(), "variable '" + name + "' declared with type void.");
    else if (sc != StorageClass::Extern && !isComplete(var.type))
        error(var.getLine(), var.getCol(),
              "variable '" + name + "' has incomplete type " + var.type->toString() + ".");
    validateType(var.type, var.getLine(), var.getCol());

    auto prior = symbolTable.find(name, Kind::VARIABLE);
    const Linkage linkage = computeLinkage(sc, fileScope, prior);
    // File-scope vars, block statics, and any `extern` (which refers to a
    // static-duration object defined elsewhere) all have static duration.
    const StorageDuration dur =
        (fileScope || sc == StorageClass::Static || sc == StorageClass::Extern)
            ? StorageDuration::Static
            : StorageDuration::Automatic;

    if (linkage != Linkage::None)
    {
        // A linked variable refers to one entity TU-wide; reconcile in the
        // linkage registry, which is separate from name-resolution scopes.
        auto g = symbolTable.findLinked(name);
        if (g)
        {
            if (g->kind != Kind::VARIABLE)
            {
                error(var.getLine(), var.getCol(),
                      "'" + name + "' redeclared as different kind (" + kindToString(g->kind) +
                          " at line " + std::to_string(g->line) + ").");
                return;
            }
            if (!arrayTypesCompatible(g->type, var.type))
                error(var.getLine(), var.getCol(),
                      "conflicting types for '" + name + "' (was " + g->type->toString() +
                          ", now " + var.type->toString() + ").");
            if (g->linkage != linkage)
                error(var.getLine(), var.getCol(),
                      "conflicting linkage for '" + name + "' (previous declaration at line " +
                          std::to_string(g->line) + ").");
            if (hasInit)
            {
                if (g->defined)
                    error(var.getLine(), var.getCol(),
                          "redefinition of '" + name + "' (previous definition at line " +
                              std::to_string(g->line) + ").");
                g->defined = true;
                g->tentative = false;
                g->node = &var;
            }
            else if (sc != StorageClass::Extern && !g->defined)
            {
                g->tentative = true;
            }
            // Compatible redeclaration merging: `T[]` and `T[N]` (matching
            // inner type) are the same object, so a complete T[N] seen after
            // an incomplete T[] (or vice versa) completes the linked symbol's
            // type for downstream use (decay, sizeof, the static image).
            if (isComplete(var.type) && !isComplete(g->type))
                g->type = var.type;
            var.symbol = g;
        }
        else
        {
            auto sym = std::make_shared<Symbol>(name, var.type, var.getLine(), var.getCol(),
                                                Kind::VARIABLE);
            sym->linkage = linkage;
            sym->duration = dur;
            if (hasInit)
                sym->defined = true;
            else if (sc != StorageClass::Extern)
                sym->tentative = true;
            symbolTable.insertLinked(name, sym);
            sym->node = &var;
            var.symbol = sym;
        }

        // Make it *visible* in the current scope (file scope for a file-scope
        // var, the block for a block-scope extern). A same-scope no-linkage
        // declaration of the same name conflicts.
        auto same = symbolTable.findSameScope(name, Kind::VARIABLE);
        if (!same)
            symbolTable.bindCurrent(name, var.symbol, Kind::VARIABLE);
        else if (same->linkage == Linkage::None)
            error(var.getLine(), var.getCol(),
                  "conflicting declaration of '" + name + "' (previous declaration at line " +
                      std::to_string(same->line) + ").");
        return;
    }

    // No linkage: block-scope local (plain or `static`).
    auto sym =
        std::make_shared<Symbol>(name, var.type, var.getLine(), var.getCol(), Kind::VARIABLE);
    sym->linkage = Linkage::None;
    sym->duration = dur;
    if (dur == StorageDuration::Static)
        sym->defined = true; // a block-scope static always defines (zero-init) storage
    if (!symbolTable.insert(name, sym, Kind::VARIABLE))
    {
        auto existing = symbolTable.findSameScope(name, Kind::VARIABLE);
        error(var.getLine(), var.getCol(),
              "redeclaration of variable '" + name + "'" +
                  (existing
                       ? " (previous declaration at line " + std::to_string(existing->line) + ")"
                       : "") +
                  ".");
        return;
    }
    sym->node = &var;
    var.symbol = sym;
}

void SemanticAnalyzer::analyzeVarDecl(VarDecl &variable)
{
    const bool fileScope = variable.global;
    const auto sc = variable.storageClass;
    bool hasInit = variable.initialization != nullptr;

    // Resolve tags in the declared type first, so an unsized array whose
    // element is a struct tag can be validated against its layout.
    resolveTags(variable.type, variable.getLine(), variable.getCol());

    // An unsized array (`int a[]`) with an initializer: deduce the outer
    // length from the initializer and rewrite the declaration to the complete
    // type BEFORE declaring the symbol, so the symbol's type and static image
    // both carry the complete type. (A non-static char a[] = "hi"; has a
    // runtime string copy, which stays an automatic object.)
    const bool unsizedWithInit =
        hasInit && (dyn_pointer_cast<ArrayType>(variable.type) &&
                    dyn_pointer_cast<ArrayType>(variable.type)->isIncomplete());
    if (unsizedWithInit)
    {
        if (deduceUnsizedArrayInit(variable))
        {
            // The deduced type is complete; carry it into the symbol below.
        }
        else
            return;
    }

    if (!fileScope && sc == StorageClass::Extern && hasInit)
        error(variable.getLine(), variable.getCol(),
              "block-scope 'extern' variable '" + variable.name + "' cannot have an initializer.");

    declareVariable(variable, fileScope, sc, hasInit);

    const bool staticDuration =
        variable.symbol && variable.symbol->duration == StorageDuration::Static;

    // A pure extern declaration may keep an incomplete (unsized) type; the
    // object itself is defined in another translation unit.
    if (!isComplete(variable.type))
    {
        if (staticDuration && !hasInit && variable.symbol && sc == StorageClass::Extern)
            return; // no data image: never emit a definition for it
        if (!isVoid(variable.type))
        {
            error(variable.getLine(), variable.getCol(),
                  "variable '" + variable.name + "' has incomplete type " +
                      variable.type->toString() + ".");
            return;
        }
    }

    if (variable.initialization)
    {
        // A non-unsized initializer is analyzed here — after declareVariable
        // put the symbol in scope, so a self-referencing initializer
        // (`int a = a = 5;`, `&full` for the enclosing struct) resolves. An
        // unsized array's initializer was already analyzed in the deduce
        // step above (the symbol did not exist yet there).
        if (!unsizedWithInit)
            analyzeExpr(*variable.initialization);
        // An object with an initializer must have a complete type: a struct or
        // union with no known layout has no slots to initialize. (A bare
        // `extern struct s x;` with no initializer stays legal while s is
        // incomplete, which is why this is gated on having an initializer.)
        // Bail out here so the static-init builder never walks a missing layout.
        if (!isComplete(variable.type))
        {
            error(variable.getLine(), variable.getCol(),
                  "variable '" + variable.name + "' has an initializer but incomplete type " +
                      variable.type->toString() + ".");
            return;
        }

        const size_t errsBeforeInit = diag.errorCount();

        // Static-duration variables require a constant initializer.
        if (staticDuration && !isConstantInitializer(variable.initialization.get()))
            error(variable.getLine(), variable.getCol(),
                  "initializer for '" + variable.name +
                      "' with static storage duration must be a constant expression.");

        // The initializer was already analyzed (deduceUnsizedArrayInit ran
        // analyzeExpr before rewriting the tree); checkInitializer only
        // checks/converts the leaves against the (now complete) target type.
        checkInitializer(variable.type, variable.initialization, staticDuration, variable.getLine(),
                         variable.getCol(), unsizedWithInit);

        // Only build a static data image if initializer validation succeeded;
        // a rejected brace list may be unnormalized or partially moved-from.
        if (staticDuration && variable.symbol && diag.errorCount() == errsBeforeInit)
        {
            // A definition's image wins over any zero image left by an earlier
            // tentative redeclaration of the same object.
            variable.symbol->staticInits.clear();
            buildStaticInits(variable.type, variable.initialization.get(),
                             variable.symbol->staticInits);
        }
    }
    else if (staticDuration && variable.symbol && variable.symbol->staticInits.empty())
    {
        // No initializer: the whole object is zero (.bss), unless a defining
        // declaration of the same object already supplied an image. Only a
        // *defined* or tentative object gets an image; a pure extern does not.
        const bool emitsData =
            variable.symbol->defined || (variable.symbol->tentative && sc != StorageClass::Extern);
        if (emitsData)
            variable.symbol->staticInits = {StaticInit::zero(sizeOfType(variable.type))};
    }
}

void SemanticAnalyzer::analyzeDeclareStmt(DeclareStmt &stmt)
{
    if (std::holds_alternative<std::vector<std::unique_ptr<VarDecl>>>(stmt.variables))
    {
        for (auto &var : std::get<std::vector<std::unique_ptr<VarDecl>>>(stmt.variables))
        {
            analyzeVarDecl(*var);
        }
    }
    else
    {
        analyzeStructDecl(*std::get<std::unique_ptr<StructDecl>>(stmt.variables));
    }
}

void SemanticAnalyzer::analyzeReturnStmt(ReturnStmt &stmt)
{
    if (!currentReturnType)
    {
        error(stmt.getLine(), stmt.col, "return statement not inside a function.");
        return;
    }
    if (stmt.returnExpression != nullptr)
    {
        analyzeAndDecay(stmt.returnExpression);
        int retLine = stmt.returnExpression->getLine();
        int retCol = stmt.returnExpression->col;
        stmt.returnExpression = convertByAssignment(std::move(stmt.returnExpression),
                                                    currentReturnType, retLine, retCol);
    }
    else
    {
        // A bare `return;` is only valid in a void function; a value-returning
        // function must return a value.
        if (!isVoid(currentReturnType))
            error(stmt.line, stmt.col, "non-void function must return a value.");
    }
}

void SemanticAnalyzer::analyzeIfStmt(IfStmt &ifStmt)
{
    analyzeAndDecay(ifStmt.condition);

    if (!isScalar(ifStmt.condition->resolvedType))
    {
        error(ifStmt.condition->getLine(), ifStmt.condition->getCol(),
              "expected pointer or integer type, got - " +
                  ifStmt.condition->resolvedType->toString());
    }

    symbolTable.enterScope();
    analyzeStatements(*ifStmt.thenBlock);
    symbolTable.exitScope();

    if (ifStmt.elseBlock)
    {
        symbolTable.enterScope();
        analyzeStatements(*ifStmt.elseBlock);
        symbolTable.exitScope();
    }
}

void SemanticAnalyzer::analyzeWhileStmt(WhileStmt &whileStmt)
{
    int prevLoopLabel = loopLabel;
    loopLabel = ++labelCounter;
    whileStmt.label = loopLabel;
    analyzeAndDecay(whileStmt.condition);

    if (!isScalar(whileStmt.condition->resolvedType))
    {
        error(whileStmt.condition->getLine(), whileStmt.condition->getCol(),
              "expected pointer or integer type, got - " +
                  whileStmt.condition->resolvedType->toString());
    }

    symbolTable.enterScope();
    analyzeStatements(*whileStmt.whileBlock);
    symbolTable.exitScope();
    loopLabel = prevLoopLabel;
}

void SemanticAnalyzer::analyzeDoWhileStmt(DoWhileStmt &doWhileStmt)
{
    int prevLoopLabel = loopLabel;
    loopLabel = ++labelCounter;
    doWhileStmt.label = loopLabel;
    analyzeAndDecay(doWhileStmt.condition);

    if (!isScalar(doWhileStmt.condition->resolvedType))
    {
        error(doWhileStmt.condition->getLine(), doWhileStmt.condition->getCol(),
              "expected pointer or integer type, got - " +
                  doWhileStmt.condition->resolvedType->toString());
    }

    symbolTable.enterScope();
    analyzeStatements(*doWhileStmt.block);
    symbolTable.exitScope();
    loopLabel = prevLoopLabel;
}

void SemanticAnalyzer::analyzeForStmt(ForStmt &forStmt)
{
    int prevLoopLabel = loopLabel;
    loopLabel = ++labelCounter;
    forStmt.label = loopLabel;
    symbolTable.enterScope();

    if (forStmt.initialization)
    {
        if (auto *x = dyn_cast<ExprStmt>(forStmt.initialization.get()))
            analyzeExprStmt(*x);
        else if (auto *d = dyn_cast<DeclareStmt>(forStmt.initialization.get()))
            analyzeDeclareStmt(*d);
    }
    if (forStmt.condition)
    {
        if (auto *x = dyn_cast<ExprStmt>(forStmt.condition.get()))
        {
            analyzeExprStmt(*x);
            if (!isScalar(x->expr->resolvedType))
            {
                error(x->expr->getLine(), x->expr->getCol(),
                      "condition in for loop must be pointer or integer got - " +
                          x->expr->resolvedType->toString());
            }
        }
    }
    if (forStmt.update)
    {
        if (auto *x = dyn_cast<ExprStmt>(forStmt.update.get()))
            analyzeExprStmt(*x);
    }

    symbolTable.enterScope();
    analyzeStatements(*forStmt.forBlock);
    symbolTable.exitScope();

    symbolTable.exitScope();
    loopLabel = prevLoopLabel;
}

void SemanticAnalyzer::analyzeBreakContinueStmt(Statement &stmt)
{
    if (loopLabel <= 0)
    {
        error(stmt.getLine(), stmt.getCol(), "no loop statements found");
    }
    if (auto *p = dyn_cast<BreakStmt>(&stmt))
    {
        p->label = loopLabel;
    }
    if (auto *p = dyn_cast<ContinueStmt>(&stmt))
    {
        p->label = loopLabel;
    }
}

void SemanticAnalyzer::analyzeFunctionDeclStmt(FunctionDeclStmt &stmt)
{
    if (stmt.declaration->storageClass == StorageClass::Static)
        error(stmt.declaration->getLine(), stmt.declaration->getCol(),
              "block-scope function '" + stmt.declaration->name + "' cannot be declared 'static'.");

    if (isArray(stmt.declaration->type))
        error(stmt.declaration->getLine(), stmt.declaration->getCol(),
              "function '" + stmt.declaration->name + "' cannot return array type " +
                  stmt.declaration->type->toString() + ".");

    resolveTags(stmt.declaration->type, stmt.declaration->getLine(), stmt.declaration->getCol());
    validateType(stmt.declaration->type, stmt.declaration->getLine(), stmt.declaration->getCol());

    std::vector<std::shared_ptr<Type>> paramTypes;
    paramTypes.reserve(stmt.declaration->parameters.size());
    for (auto &param : stmt.declaration->parameters)
    {
        resolveTags(param.type, param.line, param.col);
        validateParam(param);
        param.type = adjustParamType(param.type);
        paramTypes.push_back(param.type);
    }
    auto functionType = std::make_shared<FunctionType>(stmt.declaration->type, paramTypes,
                                                       stmt.declaration->variadic);
    declareFunction(*stmt.declaration, functionType);
}

void SemanticAnalyzer::analyzeStatements(BlockStmt &blockStmt)
{
    FileScopeGuard blockFileGuard(currentFile, blockStmt.file);
    for (auto &statement : blockStmt.statements)
    {
        FileScopeGuard stmtFileGuard(currentFile, statement->file);
        switch (statement->getKind())
        {
        case NodeKind::DeclareStmt:
        {
            auto *x = cast<DeclareStmt>(statement.get());
            analyzeDeclareStmt(*x);
            break;
        }
        case NodeKind::ExprStmt:
        {
            auto *x = cast<ExprStmt>(statement.get());
            analyzeExprStmt(*x);
            break;
        }
        case NodeKind::BlockStmt:
        {
            auto *x = cast<BlockStmt>(statement.get());
            symbolTable.enterScope();
            analyzeStatements(*x);
            symbolTable.exitScope();
            break;
        }
        case NodeKind::ReturnStmt:
        {
            auto *x = cast<ReturnStmt>(statement.get());
            analyzeReturnStmt(*x);
            break;
        }
        case NodeKind::IfStmt:
        {
            auto *x = cast<IfStmt>(statement.get());
            analyzeIfStmt(*x);
            break;
        }
        case NodeKind::WhileStmt:
        {
            auto *x = cast<WhileStmt>(statement.get());
            analyzeWhileStmt(*x);
            break;
        }
        case NodeKind::DoWhileStmt:
        {
            auto *x = cast<DoWhileStmt>(statement.get());
            analyzeDoWhileStmt(*x);
            break;
        }
        case NodeKind::ForStmt:
        {
            auto *x = cast<ForStmt>(statement.get());
            analyzeForStmt(*x);
            break;
        }
        case NodeKind::BreakStmt:
        case NodeKind::ContinueStmt:
        {
            analyzeBreakContinueStmt(*statement);
            break;
        }
        case NodeKind::FunctionDeclStmt:
        {
            auto *x = cast<FunctionDeclStmt>(statement.get());
            analyzeFunctionDeclStmt(*x);
            break;
        }
        default:
            break;
        }
    }
}

void SemanticAnalyzer::analyzeFunction(Function &node)
{
    auto prev = currentReturnType;
    currentReturnType = node.type;

    if (isArray(node.type))
        error(node.getLine(), node.getCol(),
              "function '" + node.name + "' cannot return array type " + node.type->toString() +
                  ".");

    resolveTags(node.type, node.getLine(), node.getCol());
    validateType(node.type, node.getLine(), node.getCol());

    std::vector<std::shared_ptr<Type>> paramTypes;
    paramTypes.reserve(node.parameters.size());
    for (auto &param : node.parameters)
    {
        resolveTags(param.type, param.line, param.col);
        validateParam(param);
        param.type = adjustParamType(param.type);
        paramTypes.push_back(param.type);
    }

    // Declaring with an incomplete struct param/return is fine, but defining
    // (or, elsewhere, calling) the function requires complete types so it can
    // actually pass and return those objects.
    if (node.statements)
    {
        if (!isVoid(node.type) && !isComplete(node.type))
            error(node.getLine(), node.getCol(),
                  "definition of '" + node.name + "' returns incomplete type " +
                      node.type->toString() + ".");
        for (const auto &param : node.parameters)
            if (!isComplete(param.type))
                error(param.line, param.col,
                      "parameter '" + param.name + "' has incomplete type " +
                          param.type->toString() + ".");
    }

    auto functionType = std::make_shared<FunctionType>(node.type, paramTypes, node.variadic);
    declareFunction(node, functionType);
    symbolTable.enterScope();
    for (auto &param : node.parameters)
    {
        const auto paramSymbol = std::make_shared<Symbol>(param.name, param.type, param.line,
                                                          param.col, Kind::PARAMETER);
        if (!symbolTable.insert(param.name, paramSymbol, Kind::PARAMETER))
        {
            error(param.line, param.col, "duplicate parameter '" + param.name + "'");
        }
        // Use the mangled name downstream so a parameter never aliases a
        // file-scope object of the same spelling (TACKY emits the prologue move
        // into this name; the body resolves uses to the same symbol).
        param.name = paramSymbol->uniqueName;
    }

    if (node.name == "main" && node.statements)
    {
        auto &stmts = node.statements->statements;
        if (stmts.empty() || !isa<ReturnStmt>(stmts.back().get()))
        {
            stmts.push_back(std::make_unique<ReturnStmt>(
                -1, -1, std::make_unique<IntLiterals>(-1, -1, 0, IntType::getInstance())));
        }
    }

    if (node.statements)
    {
        analyzeStatements(*node.statements);
        // if (!isVoid(node.type) && !returnsAlways(node.statements.get()))
        // {
        //     error(node.getLine(), node.getCol(),
        //           "not all control flow paths in '" + node.name + "' return a value.");
        // }
    }

    symbolTable.exitScope();
    currentReturnType = prev;
}

void SemanticAnalyzer::validate(Program &program)
{
    for (auto &node : program.nodes)
    {
        FileScopeGuard fileGuard(currentFile, node->file);
        if (auto *x = dyn_cast<Function>(node.get()))
        {
            analyzeFunction(*x);
        }
        else if (auto *x = dyn_cast<VarDecl>(node.get()))
        {
            analyzeVarDecl(*x);
        }
        else if (auto *x = dyn_cast<StructDecl>(node.get()))
        {
            analyzeStructDecl(*x);
        }
        else
        {
            throw std::runtime_error("Should not be possible to come here");
        }
    }
}

} // namespace cc::sema
