#include "preprocessor/Preprocessor.h"
#include "support/TestAssert.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

using namespace cc;
using namespace cc::diag;
using namespace cc::driver;
using namespace cc::pp;

namespace
{

// Collapse all whitespace runs into single spaces and trim ends for concise
// token-stream assertions.
std::string norm(const std::string &s)
{
    std::string out;
    bool inSpace = false;
    for (char c : s)
    {
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
        {
            if (!out.empty())
                inSpace = true;
        }
        else
        {
            if (inSpace)
            {
                out.push_back(' ');
                inSpace = false;
            }
            out.push_back(c);
        }
    }
    return out;
}

std::string runPP(const std::string &src, PPOptions opts = {}, bool expectError = false,
                  const std::string &file = "<test>")
{
    DiagnosticEngine diag(file, src);
    Preprocessor pp(diag, std::move(opts));
    std::string out = pp.preprocess(src, file);
    if (expectError)
        CC_CHECK(diag.hasErrors());
    else
        CC_CHECK(!diag.hasErrors());
    return out;
}

void testPhasesLineSplicingAndComments()
{
    // Backslash-newline inside identifier, directive, and comments.
    CC_CHECK(norm(runPP("in\\\nt ma\\\nin(void) { re\\\nturn 0; }\n")) ==
             "int main(void) { return 0; }");
    // Comments become spaces (never fuse adjacent tokens).
    CC_CHECK(norm(runPP("int/*comment*/x = 1//line\n+ 2;\n")) == "int x = 1 + 2;");
    // CRLF line endings normalized cleanly.
    CC_CHECK(norm(runPP("#define X 42\r\nint a = X;\r\n")) == "int a = 42;");
    // Unterminated block comment reports an error.
    runPP("int x; /* never closed", {}, /*expectError=*/true);
}

void testObjectAndFunctionMacros()
{
    // Space after macro name makes it object-like: `#define F (x)` vs `#define F(x) x`.
    CC_CHECK(norm(runPP("#define F (x)\nF(1)\n")) == "(x)(1)");
    CC_CHECK(norm(runPP("#define F(x) ((x) + 1)\nF(41)\n")) == "((41) + 1)");

    // Zero-param macro vs non-invocation (without '(').
    CC_CHECK(norm(runPP("#define Z() 99\nint Z = Z();\n")) == "int Z = 99;");

    // Empty argument to 1-param macro.
    CC_CHECK(norm(runPP("#define ID(x) [x]\nID()\n")) == "[]");

    // Multi-line function-like macro invocation.
    CC_CHECK(norm(runPP("#define ADD(a, b) ((a) + (b))\n"
                        "ADD(\n"
                        "  10,\n"
                        "  32\n"
                        ")\n")) == "((10) + (32))");

    // Indirect expansion: object macro expanding to function-like macro name.
    CC_CHECK(norm(runPP("#define FN(x) (x * 2)\n"
                        "#define CALL FN\n"
                        "CALL(21)\n")) == "(21 * 2)");

    // #undef removes definition.
    CC_CHECK(norm(runPP("#define A 1\n"
                        "int x = A;\n"
                        "#undef A\n"
                        "int y = A;\n")) == "int x = 1; int y = A;");
}

void testHideSetsAndRecursionGuards()
{
    // Direct self-recursion (object-like).
    CC_CHECK(norm(runPP("#define A A\nA\n")) == "A");
    CC_CHECK(norm(runPP("#define X (X + 1)\nX\n")) == "(X + 1)");

    // Mutual recursion: A -> B -> A.
    CC_CHECK(norm(runPP("#define A B\n"
                        "#define B A\n"
                        "A\n")) == "A");

    // Self-referential function-like macro.
    CC_CHECK(norm(runPP("#define F(x) F(x + 1)\n"
                        "F(0)\n")) == "F(0 + 1)");

    // Nested call of same macro in its own argument MUST expand inner call!
    CC_CHECK(norm(runPP("#define INC(x) ((x) + 1)\n"
                        "INC(INC(0))\n")) == "((((0) + 1)) + 1)");

    // Prosser hide-set intersection edge case: F(F(1)) where F expands to self.
    CC_CHECK(norm(runPP("#define G(x) (x + 10)\n"
                        "#define F(a) a\n"
                        "F(G(5))\n")) == "(5 + 10)");
}

void testStringificationAndTokenPasting()
{
    // Basic stringification, whitespace collapsing, escaping, and unexpanded arg.
    CC_CHECK(norm(runPP("#define STR(x) #x\n"
                        "#define XSTR(x) STR(x)\n"
                        "#define VAL 123\n"
                        "STR(VAL) XSTR(VAL) STR(a   +   b) STR(\"hi\")\n")) ==
             "\"VAL\" \"123\" \"a + b\" \"\\\"hi\\\"\"");

    // Token pasting + rescanning.
    CC_CHECK(norm(runPP("#define PASTE(a, b) a ## b\n"
                        "#define XPASTE(a, b) PASTE(a, b)\n"
                        "#define FOO42 999\n"
                        "PASTE(foo, bar) PASTE(FOO, 42) PASTE(only, ) PASTE(, right)\n")) ==
             "foobar 999 only right");

    // Variadic macros and GNU `, ## __VA_ARGS__` elision.
    CC_CHECK(norm(runPP("#define LOG(fmt, ...) printf(fmt, ## __VA_ARGS__)\n"
                        "LOG(\"hi\");\n"
                        "LOG(\"%d %d\", 1, 2);\n")) == "printf(\"hi\"); printf(\"%d %d\", 1, 2);");
}

void testConditionalsAndIfExprEval()
{
    // #ifdef / #ifndef / #else / #endif + inactive #error ignored.
    CC_CHECK(norm(runPP("#define ON\n"
                        "#ifdef ON\n"
                        "int a = 1;\n"
                        "#else\n"
                        "#error should not fire\n"
                        "#endif\n"
                        "#ifndef OFF\n"
                        "int b = 2;\n"
                        "#endif\n")) == "int a = 1; int b = 2;");

    // #if / #elif chains, defined X, defined(X), undefined ids -> 0.
    CC_CHECK(norm(runPP("#define VER 2\n"
                        "#if VER == 1\n"
                        "int r = 1;\n"
                        "#elif VER == 2 && defined(VER) && !defined NOPE && NOPE == 0\n"
                        "int r = 2;\n"
                        "#else\n"
                        "int r = 3;\n"
                        "#endif\n")) == "int r = 2;");

    // Operator precedence, hex/octal/binary/char literals, ternary, bitwise, shifts.
    CC_CHECK(norm(runPP("#if (0x10 + 010 + 0b100) == 28 && ('A' == 65) && ((1 << 4) == 16)\n"
                        "int ok1 = 1;\n"
                        "#endif\n"
                        "#if (0 ? 1/0 : 5) == 5 && (0 && (1/0)) == 0 && (1 || (1/0)) == 1\n"
                        "int ok2 = 1;\n"
                        "#endif\n"
                        "#if (-1 < 1U)\n"
                        "#error signed/unsigned promotion wrong\n"
                        "#else\n"
                        "int ok3 = 1;\n"
                        "#endif\n")) == "int ok1 = 1; int ok2 = 1; int ok3 = 1;");

    // Active #error, division by zero, unmatched #endif, unterminated #if.
    runPP("#error boom\n", {}, /*expectError=*/true);
    runPP("#if 1 / 0\n#endif\n", {}, /*expectError=*/true);
    runPP("#endif\n", {}, /*expectError=*/true);
    runPP("#if 1\nint x;\n", {}, /*expectError=*/true);
}

void testDirectivesPredefinedAndIncludes()
{
    // __LINE__, __FILE__, __COUNTER__, #line.
    CC_CHECK(norm(runPP("int a = __LINE__;\n"
                        "#line 100 \"fake.c\"\n"
                        "int b = __LINE__;\n"
                        "char *f = __FILE__;\n"
                        "int c1 = __COUNTER__;\n"
                        "int c2 = __COUNTER__;\n")) ==
             "int a = 1; int b = 100; char *f = \"fake.c\"; int c1 = 0; int c2 = 1;");

    // Predefined target macros + CLI -D / -U.
    PPOptions opts;
    opts.target = TargetTriple::AArch64MacOS;
    opts.stdMode = CStandard::C11;
    opts.defines.push_back({"CLI_VAL", "77"});
    opts.defines.push_back({"DROP_ME", "1"});
    opts.undefines.push_back("DROP_ME");
    CC_CHECK(norm(runPP("#if defined(__aarch64__) && defined(__APPLE__) && !defined(__x86_64__)\n"
                        "#if __STDC__ == 1 && __STDC_VERSION__ == 201112L && !defined(DROP_ME)\n"
                        "int v = CLI_VAL;\n"
                        "#endif\n"
                        "#endif\n",
                        opts)) == "int v = 77;");

    // Real filesystem #include "..." + -I + macro-expanded #include + cycle guard.
    namespace fs = std::filesystem;
    const fs::path tmpDir = fs::temp_directory_path() / "cc89_pp_unit_test";
    fs::create_directories(tmpDir / "inc");
    {
        std::ofstream h(tmpDir / "inc" / "hdr.h");
        h << "#define FROM_HDR 55\n";
    }
    {
        std::ofstream cyc(tmpDir / "inc" / "cycle.h");
        cyc << "#include \"cycle.h\"\n";
    }
    PPOptions incOpts;
    incOpts.includeDirs.push_back((tmpDir / "inc").string());
    CC_CHECK(norm(runPP("#define MY_HDR \"hdr.h\"\n"
                        "#include MY_HDR\n"
                        "int x = FROM_HDR;\n",
                        incOpts)) == "int x = 55;");
    runPP("#include \"cycle.h\"\n", incOpts, /*expectError=*/true);

    // Builtin <limits.h> and <stdio.h> headers.
    CC_CHECK(norm(runPP("#include <limits.h>\n"
                        "#if CHAR_BIT == 8 && INT_MAX == 2147483647\n"
                        "int ok = 1;\n"
                        "#endif\n")) == "int ok = 1;");

    fs::remove_all(tmpDir);
}

void testPragmaOnceAndMacroStack()
{
    namespace fs = std::filesystem;
    const fs::path tmpDir = fs::temp_directory_path() / "cc89_pp_pragma_test";
    struct TempDirGuard
    {
        fs::path dir;
        ~TempDirGuard()
        {
            std::error_code ec;
            fs::remove_all(dir, ec);
        }
    } guard{tmpDir};

    fs::create_directories(tmpDir / "sub");

    {
        std::ofstream f(tmpDir / "once.h");
        f << "#pragma once\n"
             "int once_decl;\n";
    }
    {
        // #line must not prevent #pragma once from tracking the real physical file.
        std::ofstream f(tmpDir / "once_line.h");
        f << "#line 99 \"virtual.h\"\n"
             "#pragma once\n"
             "int once_line_decl;\n";
    }
    {
        // Mutual include cycle resolved cleanly by #pragma once.
        std::ofstream fa(tmpDir / "mut_a.h");
        fa << "#pragma once\n"
              "#include \"mut_b.h\"\n"
              "int from_a;\n";
        std::ofstream fb(tmpDir / "mut_b.h");
        fb << "#pragma once\n"
              "#include \"mut_a.h\"\n"
              "int from_b;\n";
    }
    {
        // #pragma once inside an inactive branch must NOT take effect.
        std::ofstream f(tmpDir / "cond_once.h");
        f << "#if 0\n"
             "#pragma once\n"
             "#endif\n"
             "int cond_decl;\n";
    }

    {
        // Header that pushes a macro for the includer to pop.
        std::ofstream f(tmpDir / "push_in_hdr.h");
        f << "#pragma push_macro(\"CROSS\")\n"
             "#undef CROSS\n"
             "#define CROSS 99\n";
    }

    // Symlink pointing to once.h (best-effort if platform supports symlinks).
    std::error_code symEc;
    fs::create_symlink(tmpDir / "once.h", tmpDir / "once_link.h", symEc);

    PPOptions opts;
    opts.includeDirs.push_back(tmpDir.string());

    // Direct duplicate include + alternate normalized path (`sub/../once.h`) +
    // angled form (`<once.h>`) + absolute path.
    const std::string absOnce = (tmpDir / "once.h").string();
    CC_CHECK(norm(runPP("#include \"once.h\"\n"
                        "#include \"once.h\"\n"
                        "#include \"sub/../once.h\"\n"
                        "#include <once.h>\n"
                        "#include \"" +
                            absOnce + "\"\n",
                        opts)) == "int once_decl;");

    if (!symEc)
    {
        CC_CHECK(norm(runPP("#include \"once.h\"\n"
                            "#include \"once_link.h\"\n",
                            opts)) == "int once_decl;");
    }

    // #line before #pragma once still deduplicates the physical header.
    CC_CHECK(norm(runPP("#include \"once_line.h\"\n"
                        "#include \"once_line.h\"\n",
                        opts)) == "int once_line_decl;");

    // Mutual recursion with #pragma once succeeds without hitting include depth limit.
    CC_CHECK(norm(runPP("#include \"mut_a.h\"\n", opts)) == "int from_b; int from_a;");

    // Inactive #pragma once does not suppress re-inclusion.
    CC_CHECK(norm(runPP("#include \"cond_once.h\"\n"
                        "#include \"cond_once.h\"\n",
                        opts)) == "int cond_decl; int cond_decl;");

    // #pragma push_macro / pop_macro: nested stack, unaffected by macros named
    // push_macro / pop_macro (matches c-testsuite 00206.c).
    CC_CHECK(norm(runPP("#define pop_macro foobar1\n"
                        "#define push_macro foobar2\n"
                        "#define X 111\n"
                        "int a = X;\n"
                        "#pragma push_macro(\"X\")\n"
                        "#undef X\n"
                        "#define X 222\n"
                        "int b = X;\n"
                        "#pragma push_macro(\"X\")\n"
                        "#undef X\n"
                        "#define X 333\n"
                        "int c = X;\n"
                        "#pragma pop_macro(\"X\")\n"
                        "int d = X;\n"
                        "#pragma pop_macro(\"X\")\n"
                        "int e = X;\n")) ==
             "int a = 111; int b = 222; int c = 333; int d = 222; int e = 111;");

    // Function-like macro saved, replaced with object-like, then restored intact.
    CC_CHECK(norm(runPP("#define FN(a, b) ((a) + (b))\n"
                        "#pragma push_macro(\"FN\")\n"
                        "#undef FN\n"
                        "#define FN 999\n"
                        "int a = FN;\n"
                        "#pragma pop_macro(\"FN\")\n"
                        "int b = FN(3, 4);\n")) == "int a = 999; int b = ((3) + (4));");

    // Stack is shared across #include boundaries (push in header, pop in includer).
    CC_CHECK(norm(runPP("#define CROSS 1\n"
                        "#include \"push_in_hdr.h\"\n"
                        "int a = CROSS;\n"
                        "#pragma pop_macro(\"CROSS\")\n"
                        "int b = CROSS;\n",
                        opts)) == "int a = 99; int b = 1;");

    // Malformed push_macro/pop_macro pragmas are ignored without corrupting state.
    CC_CHECK(norm(runPP("#define SAFE 5\n"
                        "#pragma push_macro(SAFE)\n"
                        "#pragma pop_macro()\n"
                        "#pragma pop_macro(\"SAFE\")\n"
                        "int s = SAFE;\n")) == "int s = 5;");

    // Pushing an undefined macro, defining it, then popping restores undefined state.
    CC_CHECK(norm(runPP("#pragma push_macro(\"UNDEF_M\")\n"
                        "#define UNDEF_M 42\n"
                        "int a = UNDEF_M;\n"
                        "#pragma pop_macro(\"UNDEF_M\")\n"
                        "#ifdef UNDEF_M\n"
                        "int bad = 1;\n"
                        "#else\n"
                        "int ok = 1;\n"
                        "#endif\n")) == "int a = 42; int ok = 1;");

    // Popping an empty macro stack is a no-op (must not undefine current macro).
    CC_CHECK(norm(runPP("#define KEEP 7\n"
                        "#pragma pop_macro(\"KEEP\")\n"
                        "int k = KEEP;\n")) == "int k = 7;");

    // push_macro/pop_macro inside inactive #if 0 must be ignored.
    CC_CHECK(norm(runPP("#define STAY 10\n"
                        "#pragma push_macro(\"STAY\")\n"
                        "#undef STAY\n"
                        "#define STAY 20\n"
                        "#if 0\n"
                        "#pragma pop_macro(\"STAY\")\n"
                        "#endif\n"
                        "int s = STAY;\n")) == "int s = 20;");
}

} // namespace

int main()
{
    testPhasesLineSplicingAndComments();
    testObjectAndFunctionMacros();
    testHideSetsAndRecursionGuards();
    testStringificationAndTokenPasting();
    testConditionalsAndIfExprEval();
    testDirectivesPredefinedAndIncludes();
    testPragmaOnceAndMacroStack();
    std::cout << "test_preprocessor: all assertions passed\n";
    return 0;
}
