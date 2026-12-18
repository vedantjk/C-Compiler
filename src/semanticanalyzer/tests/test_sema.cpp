#include "lexer/lexer.h"
#include "parser/parser.h"
#include "semanticanalyzer/SemanticAnalyzer.h"

#include "support/TestAssert.h"
#include <iostream>
#include <memory>
#include <string>

using namespace cc;
using namespace cc::ast;
using namespace cc::diag;
using namespace cc::lexer;
using namespace cc::parser;
using namespace cc::sema;
using namespace cc::types;

namespace
{

struct SemaResult
{
    DiagnosticEngine diag;
    TypeContext typeCtx;
    std::unique_ptr<Program> program;

    explicit SemaResult(const std::string &src) : diag("<test>", src) {}
};

std::unique_ptr<SemaResult> analyzeSource(const std::string &src)
{
    auto res = std::make_unique<SemaResult>(src);
    Lexer lex(src, res->diag);
    auto tokens = lex.generateTokens();
    if (res->diag.hasErrors())
        return res;
    Parser parser(tokens, res->diag);
    res->program = parser.ParseProgram();
    if (res->diag.hasErrors())
        return res;
    SemanticAnalyzer sema(res->diag, res->typeCtx);
    sema.validate(*res->program);
    return res;
}

bool hasErrorContaining(const DiagnosticEngine &diag, const std::string &needle)
{
    for (const auto &e : diag.getErrors())
        if (e.message.find(needle) != std::string::npos)
            return true;
    return false;
}

void testInvalidStaticInitializersDoNotCrash()
{
    // Regression tests for Issue #20: invalid static compound initializers must
    // report clean diagnostics without crashing or invoking UB.
    {
        auto r = analyzeSource("int main(void) { static int x = {1, 2}; return x; }\n");
        CC_CHECK(r->diag.hasErrors());
        CC_CHECK(hasErrorContaining(r->diag, "scalar"));
    }
    {
        auto r = analyzeSource("static int a[2] = {1, 2, 3};\nint main(void) { return a[0]; }\n");
        CC_CHECK(r->diag.hasErrors());
        CC_CHECK(hasErrorContaining(r->diag, "too many elements"));
    }
    {
        auto r = analyzeSource("struct s { int a; int b; };\n"
                               "static struct s x = {1, 2, 3};\n"
                               "int main(void) { return x.a; }\n");
        CC_CHECK(r->diag.hasErrors());
        CC_CHECK(hasErrorContaining(r->diag, "too many elements"));
    }
    {
        auto r =
            analyzeSource("int main(void) { int local = 5; static int *p = &local; return *p; }\n");
        CC_CHECK(r->diag.hasErrors());
        CC_CHECK(hasErrorContaining(r->diag, "constant expression"));
    }
}

void testUnsizedArraysAndBraceElision()
{
    {
        auto r = analyzeSource("int a[] = {1, 2, 3};\n"
                               "char s[] = \"hi\";\n"
                               "int m[][2] = {1, 2, 3, 4};\n"
                               "int main(void) { return a[2] + s[0] + m[1][1]; }\n");
        CC_CHECK(!r->diag.hasErrors());
        // Verify deduced types on file-scope VarDecls.
        auto *aDecl = cast<VarDecl>(r->program->nodes[0].get());
        auto *sDecl = cast<VarDecl>(r->program->nodes[1].get());
        auto *mDecl = cast<VarDecl>(r->program->nodes[2].get());
        CC_CHECK(sizeOfType(aDecl->type, r->typeCtx) == 12);
        CC_CHECK(sizeOfType(sDecl->type, r->typeCtx) == 3);
        CC_CHECK(sizeOfType(mDecl->type, r->typeCtx) == 16);
    }
    {
        auto r = analyzeSource("int main(void) { int a[]; return 0; }\n");
        CC_CHECK(r->diag.hasErrors());
        CC_CHECK(hasErrorContaining(r->diag, "incomplete"));
    }
}

void testStaticAddressConstantFolding()
{
    auto r = analyzeSource("static int x = 7;\n"
                           "static int a[4] = {1, 2, 3, 4};\n"
                           "static int *px = &x;\n"
                           "static int *pa = &a[2];\n"
                           "int main(void) { return *px + *pa; }\n");
    CC_CHECK(!r->diag.hasErrors());
    auto *px = cast<VarDecl>(r->program->nodes[2].get());
    auto *pa = cast<VarDecl>(r->program->nodes[3].get());
    CC_CHECK(px->symbol->staticInits.size() == 1);
    CC_CHECK(px->symbol->staticInits[0].kind == StaticInit::Kind::PointerLabel);
    CC_CHECK(px->symbol->staticInits[0].strVal == "x");
    CC_CHECK(px->symbol->staticInits[0].intVal == 0);

    CC_CHECK(pa->symbol->staticInits.size() == 1);
    CC_CHECK(pa->symbol->staticInits[0].kind == StaticInit::Kind::PointerLabel);
    CC_CHECK(pa->symbol->staticInits[0].strVal == "a");
    CC_CHECK(pa->symbol->staticInits[0].intVal == 8);
}

void testForwardDeclaredMain()
{
    // Regression test for Issue #25: forward declaration of main() has
    // node.statements == nullptr and must not segfault.
    auto r = analyzeSource("int main(void);\nint main(void) { return 0; }\n");
    CC_CHECK(!r->diag.hasErrors());
}

void testTypeContextIsolationAcrossCompiles()
{
    auto r1 = analyzeSource("struct S { int x; };\nint main(void) { struct S s; return 0; }\n");
    auto r2 = analyzeSource(
        "struct S { double d; long y; };\nint main(void) { struct S s; return 0; }\n");
    CC_CHECK(!r1->diag.hasErrors());
    CC_CHECK(!r2->diag.hasErrors());

    auto *s1 = cast<StructDecl>(r1->program->nodes[0].get());
    auto *s2 = cast<StructDecl>(r2->program->nodes[0].get());
    CC_CHECK(sizeOfType(s1->baseType, r1->typeCtx) == 4);
    CC_CHECK(sizeOfType(s2->baseType, r2->typeCtx) == 16);
}

} // namespace

int main()
{
    testInvalidStaticInitializersDoNotCrash();
    testUnsizedArraysAndBraceElision();
    testStaticAddressConstantFolding();
    testForwardDeclaredMain();
    testTypeContextIsolationAcrossCompiles();
    std::cout << "test_sema: all assertions passed\n";
    return 0;
}
