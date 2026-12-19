#include "preprocessor/Preprocessor.h"
#include "support/TestAssert.h"

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace cc;
using namespace cc::diag;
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

std::filesystem::path makeUniqueTempDir(const std::string &prefix)
{
    static std::atomic<uint64_t> counter{0};
    std::random_device rd;
    const uint64_t suffix = (static_cast<uint64_t>(rd()) << 32) ^ ++counter;
    return std::filesystem::temp_directory_path() / (prefix + "_" + std::to_string(suffix));
}

struct TempDirGuard
{
    std::filesystem::path dir;
    ~TempDirGuard()
    {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

std::string runPP(const std::string &src, PPOptions opts = {}, bool expectError = false,
                  const std::string &file = "<test>")
{
    DiagnosticEngine diag(file, src);
    Preprocessor pp(diag, std::move(opts));
    std::string out = pp.preprocess(src, file);
    if (expectError)
    {
        if (!diag.hasErrors())
            std::cerr << "Expected preprocessor error, but succeeded with output:\n" << out << '\n';
        CC_CHECK(diag.hasErrors());
    }
    else
    {
        if (diag.hasErrors())
            diag.print();
        CC_CHECK(!diag.hasErrors());
    }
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

    // Prosser hide-set intersection: f(2)(9) -> 2*9*g (canonical Dave Prosser example).
    CC_CHECK(norm(runPP("#define f(a) a*g\n"
                        "#define g(a) f(a)\n"
                        "f(2)(9)\n")) == "2*9*g");

    // Function-like macro passed as argument expands inside outer parameter.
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
    opts.macroActions.push_back({true, "CLI_VAL", "77"});
    opts.macroActions.push_back({true, "DROP_ME", "1"});
    opts.macroActions.push_back({false, "DROP_ME", ""});
    CC_CHECK(norm(runPP("#if defined(__aarch64__) && defined(__APPLE__) && !defined(__x86_64__)\n"
                        "#if __STDC__ == 1 && __STDC_VERSION__ == 201112L && !defined(DROP_ME)\n"
                        "int v = CLI_VAL;\n"
                        "#endif\n"
                        "#endif\n",
                        opts)) == "int v = 77;");

    // Real filesystem #include "..." + -I + macro-expanded #include + cycle guard.
    namespace fs = std::filesystem;
    const fs::path tmpDir = makeUniqueTempDir("cc89_pp_unit_test");
    TempDirGuard tmpGuard{tmpDir};
    fs::create_directories(tmpDir / "inc");
    {
        std::ofstream h(tmpDir / "inc" / "hdr.h");
        h << "#define FROM_HDR 55\n";
    }
    {
        std::ofstream cyc(tmpDir / "inc" / "cycle.h");
        cyc << "#include \"cycle.h\"\n";
    }
    {
        std::ofstream unbal(tmpDir / "inc" / "unbalanced.h");
        unbal << "#if 1\nint inside;\n";
    }
    PPOptions incOpts;
    incOpts.includeDirs.push_back((tmpDir / "inc").string());
    CC_CHECK(norm(runPP("#define MY_HDR \"hdr.h\"\n"
                        "#include MY_HDR\n"
                        "int x = FROM_HDR;\n",
                        incOpts)) == "int x = 55;");
    runPP("#include \"cycle.h\"\n", incOpts, /*expectError=*/true);
    // Unbalanced #if inside an included header must be diagnosed.
    runPP("#include \"unbalanced.h\"\n#endif\n", incOpts, /*expectError=*/true);

    // Builtin <limits.h> and <stdio.h> headers.
    CC_CHECK(norm(runPP("#include <limits.h>\n"
                        "#if CHAR_BIT == 8 && INT_MAX == 2147483647\n"
                        "int ok = 1;\n"
                        "#endif\n")) == "int ok = 1;");
}

void testPragmaOnceAndMacroStack()
{
    namespace fs = std::filesystem;
    const fs::path tmpDir = makeUniqueTempDir("cc89_pp_pragma_test");
    TempDirGuard guard{tmpDir};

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

void testConformanceAndSafetyFixes()
{
    // C1: C99 §6.10.3.3 — '##' arriving via macro argument must NOT paste.
    CC_CHECK(norm(runPP("#define hash_hash # ## #\n"
                        "#define mkstr(a) # a\n"
                        "#define in_between(a) mkstr(a)\n"
                        "#define join(c, d) in_between(c hash_hash d)\n"
                        "char p[] = join(x, y);\n")) == "char p[] = \"x ## y\";");

    // C1 (second half): argument ending in '##' must not suppress pre-expansion
    // of the next parameter.
    CC_CHECK(norm(runPP("#define VAL 99\n"
                        "#define HASH_HASH # ## #\n"
                        "#define PAIR(a, b) a b\n"
                        "PAIR(HASH_HASH, VAL)\n")) == "## 99");

    // C2: GNU named variadic `args...` (multi-arg, 0-arg, and `, ## args` elision).
    CC_CHECK(norm(runPP("#define L(fmt, args...) printf(fmt, args)\n"
                        "#define M(fmt, args...) f(fmt, ## args)\n"
                        "L(\"%d %d\", 1, 2);\n"
                        "M(\"x\");\n"
                        "M(\"x\", 1, 2);\n")) ==
             "printf(\"%d %d\", 1, 2); f(\"x\"); f(\"x\", 1, 2);");

    // C4 & M8: consecutive #line directives compute delta from physical line,
    // strict digit validation, filename unescaping, and no INT_MAX overflow UB.
    CC_CHECK(norm(runPP("#line 100\n"
                        "#line 200\n"
                        "int a = __LINE__;\n"
                        "#line 50 \"dir\\\\sub.c\"\n"
                        "char *f = __FILE__;\n"
                        "#line 2147483647\n"
                        "\n"
                        "int big = __LINE__;\n")) ==
             "int a = 200; char *f = \"dir\\\\sub.c\"; int big = 2147483648;");
    runPP("#line 0x10\n", {}, /*expectError=*/true);
    runPP("#line 10abc\n", {}, /*expectError=*/true);
    runPP("#line 0\n", {}, /*expectError=*/true);
    runPP("#line 2147483648\n", {}, /*expectError=*/true);

    // C5: `defined` produced by a macro works even when the operand IS defined.
    CC_CHECK(norm(runPP("#define FOO 1\n"
                        "#define IS_FOO defined(FOO)\n"
                        "#define D defined\n"
                        "#define ID(x) x\n"
                        "#if IS_FOO && D FOO && ID(defined(FOO)) && !defined(NOT_HERE)\n"
                        "int ok = 1;\n"
                        "#endif\n")) == "int ok = 1;");

    // C7 & M6: deep #if nesting, deep unary ops, deep macro nesting, and macro
    // bombs must fail cleanly without crashing.
    {
        std::string deepParen = "#if ";
        for (int i = 0; i < 250; ++i)
            deepParen += "(";
        deepParen += "1";
        for (int i = 0; i < 250; ++i)
            deepParen += ")";
        deepParen += "\nint x;\n#endif\n";
        runPP(deepParen, {}, /*expectError=*/true);

        std::string deepUnary = "#if ";
        for (int i = 0; i < 250; ++i)
            deepUnary += "-";
        deepUnary += "1\nint x;\n#endif\n";
        runPP(deepUnary, {}, /*expectError=*/true);

        std::string deepMacro = "#define ID(x) x\n";
        for (int i = 0; i < 280; ++i)
            deepMacro += "ID(";
        deepMacro += "1";
        for (int i = 0; i < 280; ++i)
            deepMacro += ")";
        deepMacro += "\n";
        runPP(deepMacro, {}, /*expectError=*/true);

        std::string bomb = "#define B0 x x\n";
        for (int i = 1; i <= 25; ++i)
            bomb += "#define B" + std::to_string(i) + " B" + std::to_string(i - 1) + " B" +
                    std::to_string(i - 1) + "\n";
        bomb += "B25\n";
        runPP(bomb, {}, /*expectError=*/true);

        // B2 regression: nested parameter-duplicating macro bomb must hit token
        // budget inside substituteArgs before OOM.
        std::string paramBomb = "#define DUP10(x) x x x x x x x x x x\n"
                                "DUP10(DUP10(DUP10(DUP10(DUP10(DUP10(DUP10(1)))))))\n";
        runPP(paramBomb, {}, /*expectError=*/true);

        // B1 regression: many independent top-level expansions must NOT trip the
        // per-expansion budget.
        std::string many = "#define ONE 1\n";
        many.reserve(250000 * 3);
        for (int i = 0; i < 210000; ++i)
            many += "ONE ";
        many += "\n";
        const std::string manyOut = runPP(many);
        CC_CHECK(!manyOut.empty());
    }

    // Escape special characters in __FILE__ after #line with escapes, and
    // multi-line spliced #line directive.
    CC_CHECK(norm(runPP("#line 1 \"a\\nb.c\"\n"
                        "char *f = __FILE__;\n"
                        "#line 300 \\\n"
                        "\"spliced.c\"\n"
                        "int ln = __LINE__;\n")) == "char *f = \"a\\nb.c\"; int ln = 300;");

    // Wide/UTF character literals: full width for L'\x100' and unsigned U'a'.
    CC_CHECK(norm(runPP("#if L'\\x100' == 256 && (U'a' - 98 > 0)\n"
                        "int utf_ok = 1;\n"
                        "#endif\n")) == "int utf_ok = 1;");

    // M1: wide/UTF string & char literal prefixes + separator prevention.
    CC_CHECK(norm(runPP("#define W(s) L ## s\n"
                        "#define U8(s) u8 ## s\n"
                        "#define P L\n"
                        "#if L'a' == 97\n"
                        "W(\"hi\") U8(\"ok\") P\"sep\"\n"
                        "#endif\n")) == "L\"hi\" u8\"ok\" L \"sep\"");

    // M2: stray '#' (including trailing '#') diagnosed at #define time, plus
    // `#define F(a,)`, `#define defined`, `#undef defined`, and bad __VA_ARGS__.
    runPP("#define F(x) x #\n", {}, /*expectError=*/true);
    runPP("#define F(x) # y\n", {}, /*expectError=*/true);
    runPP("#define F(a,) a\n", {}, /*expectError=*/true);
    runPP("#define defined 1\n", {}, /*expectError=*/true);
    runPP("#undef defined\n", {}, /*expectError=*/true);
    runPP("#define F(x) __VA_ARGS__\n", {}, /*expectError=*/true);
    runPP("#define F(__VA_ARGS__) 1\n", {}, /*expectError=*/true);

    // M3: arguments pre-expanded once per argument (`TWICE(__COUNTER__)` -> `0 0`).
    CC_CHECK(norm(runPP("#define TWICE(x) x x\n"
                        "TWICE(__COUNTER__)\n")) == "0 0");

    // M7: ordered CLI -D / -U actions, function-like -D, and invalid -D rejection.
    {
        PPOptions ordOpts;
        ordOpts.macroActions.push_back({true, "FOO", "1"});
        ordOpts.macroActions.push_back({false, "FOO", ""});
        ordOpts.macroActions.push_back({true, "FOO", "2"});
        ordOpts.macroActions.push_back({true, "MAX(a,b)", "((a)>(b)?(a):(b))"});
        CC_CHECK(norm(runPP("int x = FOO; int y = MAX(3, 5);\n", ordOpts)) ==
                 "int x = 2; int y = ((3)>(5)?(3):(5));");

        PPOptions bad1;
        bad1.macroActions.push_back({true, "1X", "1"});
        runPP("int a;\n", bad1, /*expectError=*/true);

        PPOptions bad2;
        bad2.macroActions.push_back({true, "A B", "1"});
        runPP("int a;\n", bad2, /*expectError=*/true);

        PPOptions bad3;
        bad3.macroActions.push_back({true, "F(a)x)", "1"});
        runPP("int a;\n", bad3, /*expectError=*/true);
    }

    // M9: target-dependent char signedness (aarch64-linux unsigned char vs x86_64 signed).
    {
        PPOptions armOpts;
        armOpts.target = TargetTriple::AArch64Linux;
        CC_CHECK(norm(runPP("#include <limits.h>\n"
                            "#if defined(__CHAR_UNSIGNED__) && CHAR_MIN == 0 && '\\xff' > 0\n"
                            "int ok = 1;\n"
                            "#endif\n",
                            armOpts)) == "int ok = 1;");

        PPOptions x86Opts;
        x86Opts.target = TargetTriple::X86_64Linux;
        CC_CHECK(norm(runPP("#include <limits.h>\n"
                            "#if !defined(__CHAR_UNSIGNED__) && CHAR_MIN == -128 && '\\xff' < 0\n"
                            "#if defined(__x86_64) && defined(_LP64) && __CHAR_BIT__ == 8 && "
                            "__SIZEOF_POINTER__ == 8\n"
                            "int ok = 1;\n"
                            "#endif\n"
                            "#endif\n",
                            x86Opts)) == "int ok = 1;");
    }

    // Invalid integer suffixes in #if expressions.
    runPP("#if 1uu\n#endif\n", {}, /*expectError=*/true);
    runPP("#if 1lul\n#endif\n", {}, /*expectError=*/true);

    // 3-level nested #if / #elif / #else.
    CC_CHECK(norm(runPP("#if 1\n"
                        "  #if 0\n"
                        "    int bad1;\n"
                        "  #elif 1\n"
                        "    #if 0\n"
                        "      int bad2;\n"
                        "    #else\n"
                        "      int deep_ok = 7;\n"
                        "    #endif\n"
                        "  #else\n"
                        "    int bad3;\n"
                        "  #endif\n"
                        "#endif\n")) == "int deep_ok = 7;");

    // Serializer token-pasting prevention: `+ +`, `- -`, `/ /`, `a - > b`, `x . 1`.
    CC_CHECK(norm(runPP("#define PLUS +\n"
                        "#define MINUS -\n"
                        "#define SLASH /\n"
                        "#define GT >\n"
                        "#define DOT .\n"
                        "PLUS PLUS MINUS MINUS SLASH SLASH a MINUS GT b x DOT 1\n")) ==
             "+ + - - / / a - > b x . 1");
}

void testLocationsDiagnosticsAndDirectivesInArgs()
{
    namespace fs = std::filesystem;
    const fs::path tmpDir = makeUniqueTempDir("cc89_pp_loc_test");
    TempDirGuard guard{tmpDir};
    fs::create_directories(tmpDir);

    {
        std::ofstream f(tmpDir / "bad.h");
        f << "int ok1;\n"
             "int ok2;\n"
             "#error boom inside header\n";
    }
    {
        std::ofstream f(tmpDir / "warn.h");
        f << "int ok;\n"
             "#warning care in header\n";
    }
    {
        std::ofstream f(tmpDir / "good.h");
        f << "int from_hdr_1;\n"
             "int from_hdr_2;\n";
    }
    {
        std::ofstream f(tmpDir / "arg_piece.h");
        f << "40 + 2\n";
    }

    // M4: error inside an included header reports the header's filename, line,
    // and source snippet (not the main file's line 3).
    {
        PPOptions opts;
        opts.includeDirs.push_back(tmpDir.string());
        const std::string mainSrc = "#include \"bad.h\"\nint main_line_2;\nint main_line_3;\n";
        DiagnosticEngine diag("main.c", mainSrc);
        Preprocessor pp(diag, opts);
        pp.preprocess(mainSrc, "main.c");
        CC_CHECK(diag.hasErrors());
        CC_CHECK(diag.errorCount() == 1);
        const auto &err = diag.getErrors()[0];
        CC_CHECK(err.location.line == 3);
        CC_CHECK(err.location.file.find("bad.h") != std::string::npos);
        std::ostringstream oss;
        diag.print(oss);
        const std::string printed = oss.str();
        CC_CHECK(printed.find("bad.h:3:") != std::string::npos);
        CC_CHECK(printed.find("error: #error boom inside header") != std::string::npos);
        CC_CHECK(printed.find("#error boom inside header") != std::string::npos);
    }

    // M4: #warning routes through DiagnosticEngine as Severity::Warning without
    // setting hasErrors(), attributed to the header's file and line.
    {
        PPOptions opts;
        opts.includeDirs.push_back(tmpDir.string());
        const std::string mainSrc = "#include \"warn.h\"\nint after;\n";
        DiagnosticEngine diag("main.c", mainSrc);
        Preprocessor pp(diag, opts);
        const std::string out = pp.preprocess(mainSrc, "main.c");
        CC_CHECK(!diag.hasErrors());
        CC_CHECK(diag.hasWarnings());
        CC_CHECK(diag.warningCount() == 1);
        const auto &w = diag.getWarnings()[0];
        CC_CHECK(w.severity == Severity::Warning);
        CC_CHECK(w.location.line == 2);
        CC_CHECK(w.location.file.find("warn.h") != std::string::npos);
        std::ostringstream oss;
        diag.print(oss);
        CC_CHECK(oss.str().find("warning: #warning care in header") != std::string::npos);
        CC_CHECK(norm(out) == "int ok; int after;");
    }

    // C3: emitLineMarkers emits exact `# <line> "<file>"` markers across
    // multi-line comments, backslash-newline splices, #include, multi-line
    // macro calls, and inactive #if 0 branches.
    {
        PPOptions opts;
        opts.includeDirs.push_back(tmpDir.string());
        opts.emitLineMarkers = true;
        const std::string src = "/* line 1\n"
                                "   line 2 */\n"
                                "int after_comment;\n"
                                "#include \"good.h\"\n"
                                "int after_include;\n"
                                "#define ADD(a, b) ((a) + (b))\n"
                                "int sum = ADD(\n"
                                "    1,\n"
                                "    2\n"
                                ");\n"
                                "#if 0\n"
                                "#include \"nonexistent.h\"\n"
                                "#endif\n"
                                "int final_line;\n";
        const std::string out = runPP(src, opts, /*expectError=*/false, "main.c");
        CC_CHECK(out.find("# 3 \"main.c\"\nint after_comment;") != std::string::npos);
        CC_CHECK(out.find("good.h\"\nint from_hdr_1;") != std::string::npos);
        CC_CHECK(out.find("# 5 \"main.c\"\nint after_include;") != std::string::npos);
        CC_CHECK(out.find("# 14 \"main.c\"\nint final_line;") != std::string::npos);
    }

    // C3: GNU linemarkers (`# 33 "from_i.c" 1` and GCC 11+ `# 0 "<built-in>"`) are accepted.
    CC_CHECK(norm(runPP("# 0 \"<built-in>\"\n"
                        "# 33 \"from_i.c\" 1\n"
                        "int ln = __LINE__;\n"
                        "char *fn = __FILE__;\n")) == "int ln = 33; char *fn = \"from_i.c\";");

    // B3 regression: macro-expanded '#' at start of line must be indented so
    // the lexer never misinterprets `# 7` as a linemarker.
    {
        PPOptions opts;
        opts.emitLineMarkers = true;
        const std::string out = runPP("#define H #\nH 7\n", opts, /*expectError=*/false, "t.c");
        CC_CHECK(out.find("\n # 7") != std::string::npos);
    }

    // B1 regression (ASan UAF check): #undef, #define, and #pragma pop_macro
    // targeting the in-flight macro inside its own argument list must remain
    // memory-safe and preserve the original macro's definition for the call.
    CC_CHECK(norm(runPP("#define F(x) [x]\n"
                        "F(\n"
                        "#undef F\n"
                        "1)\n"
                        "#define G(x) (x + 1)\n"
                        "G(\n"
                        "#undef G\n"
                        "#define G(a, b) (a - b)\n"
                        "5)\n"
                        "#define P(x) {x}\n"
                        "#pragma push_macro(\"P\")\n"
                        "#undef P\n"
                        "#define P(x) <x>\n"
                        "P(\n"
                        "#pragma pop_macro(\"P\")\n"
                        "9)\n")) == "[1] (5 + 1) <9>");

    // M5: conditional directives (#ifdef/#else/#endif, nested #if, #define,
    // and #include) inside multi-line function-like macro argument lists.
    {
        PPOptions opts;
        opts.includeDirs.push_back(tmpDir.string());
        CC_CHECK(norm(runPP("#define CALL(a, b) ((a) + (b))\n"
                            "#define USE_B 1\n"
                            "int r1 = CALL(10,\n"
                            "#ifdef USE_B\n"
                            "    20\n"
                            "#else\n"
                            "    99\n"
                            "#endif\n"
                            ");\n"
                            "int r2 = CALL(10,\n"
                            "#ifdef NOT_DEF\n"
                            "    99\n"
                            "#else\n"
                            "    30\n"
                            "#endif\n"
                            ");\n"
                            "int r3 = CALL(1,\n"
                            "#include \"arg_piece.h\"\n"
                            ");\n",
                            opts)) ==
                 "int r1 = ((10) + (20)); int r2 = ((10) + (30)); int r3 = ((1) + (40 + 2));");

        // Nested #if inside a macro argument that also alters comma count.
        CC_CHECK(norm(runPP("#define PAIR(a, b) ((a) * (b))\n"
                            "int p = PAIR(\n"
                            "#if 1\n"
                            "    3,\n"
                            "  #if 0\n"
                            "    999\n"
                            "  #else\n"
                            "    4\n"
                            "  #endif\n"
                            "#endif\n"
                            ");\n")) == "int p = ((3) * (4));");
    }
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
    testConformanceAndSafetyFixes();
    testLocationsDiagnosticsAndDirectivesInArgs();
    std::cout << "test_preprocessor: all assertions passed\n";
    return 0;
}
