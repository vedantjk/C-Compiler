// test_driver.cpp - Tests for the cc89 compiler driver CLI (Issue #2).
//
// Standalone C++20 test executable: zero external test framework, same
// assert-macro style as test_lexer.cpp. Links only DriverOptions.cpp, so it
// stays decoupled from the rest of the compiler.

#include "driver/DriverOptions.h"

#include <filesystem>
#include <initializer_list>
#include <iostream>
#include <set>
#include <string>
#include <vector>

using namespace cc::driver;
using namespace cc::tacky;

// ============================================================
// Test infrastructure
// ============================================================

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++g_checks;                                                                                \
        if (!(cond))                                                                               \
        {                                                                                          \
            ++g_failures;                                                                          \
            std::cerr << "  FAIL: " << __LINE__ << ": " << #cond << "\n";                          \
        }                                                                                          \
    } while (0)

static DriverParseResult parse(std::initializer_list<const char *> flags)
{
    std::vector<std::string> args;
    for (const char *flag : flags)
        args.emplace_back(flag);
    return parseDriverArgs(args);
}

// ============================================================
// Defaults
// ============================================================

static void test_defaults()
{
    const DriverParseResult r = parse({"x.c"});
    CHECK(r.ok());
    CHECK(!r.showHelp);
    CHECK(r.options.stage == DriverStage::LinkExecutable);
    CHECK(r.options.stdMode == CStandard::C89);
    CHECK(r.options.target == TargetTriple::X86_64Linux);
    CHECK(!r.options.optFlags.any());
    CHECK(!r.options.debugAST);
    CHECK(r.options.inputPath == "x.c");
    CHECK(r.options.outputPath.empty());
    CHECK(r.options.includeDirs.empty());
    CHECK(r.options.defines.empty());
    CHECK(r.options.linkFlags.empty());
}

// ============================================================
// Stage flags
// ============================================================

static void test_stage_flags()
{
    CHECK(parse({"-S", "x.c"}).options.stage == DriverStage::EmitAsm);
    CHECK(parse({"-c", "x.c"}).options.stage == DriverStage::CompileObject);
    CHECK(parse({"--compile", "x.c"}).options.stage == DriverStage::LinkExecutable);
    CHECK(parse({"--lex", "x.c"}).options.stage == DriverStage::Lex);
    CHECK(parse({"--parse", "x.c"}).options.stage == DriverStage::Parse);
    CHECK(parse({"--validate", "x.c"}).options.stage == DriverStage::Validate);
    CHECK(parse({"--tacky", "x.c"}).options.stage == DriverStage::Tacky);
    CHECK(parse({"--codegen", "x.c"}).options.stage == DriverStage::Codegen);

    // Last stage flag wins.
    CHECK(parse({"--lex", "-S", "x.c"}).options.stage == DriverStage::EmitAsm);
    CHECK(parse({"-S", "--codegen", "x.c"}).options.stage == DriverStage::Codegen);

    // --debugAST
    CHECK(parse({"--debugAST", "x.c"}).options.debugAST);
}

// ============================================================
// Help
// ============================================================

static void test_help()
{
    const DriverParseResult h1 = parse({"-h"});
    CHECK(h1.showHelp);
    CHECK(h1.ok()); // help suppresses the "no input file" error

    const DriverParseResult h2 = parse({"--help", "x.c"});
    CHECK(h2.showHelp);
    CHECK(h2.ok());

    const DriverParseResult h3 = parse({"--help", "--bogus"});
    CHECK(h3.showHelp); // showHelp is set before the error is hit
}

// ============================================================
// Optimization flags
// ============================================================

static void test_optimization_flags()
{
    for (const char *f : {"-O", "-O1", "-O2", "--optimize"})
    {
        const OptimizationFlags &flags = parse({f, "x.c"}).options.optFlags;
        CHECK(flags.foldConstants);
        CHECK(flags.eliminateUnreachableCode);
        CHECK(flags.propagateCopies);
        CHECK(flags.eliminateDeadStores);
        CHECK(flags.any());
    }

    // -O0 clears everything.
    CHECK(!parse({"-O0", "x.c"}).options.optFlags.any());
    CHECK(!parse({"-O2", "-O0", "x.c"}).options.optFlags.any());

    // Last -O* wins.
    CHECK(parse({"-O2", "-O0", "x.c"}).options.optFlags.foldConstants == false);
    CHECK(parse({"-O0", "-O", "x.c"}).options.optFlags.foldConstants == true);
    CHECK(parse({"-O0", "--optimize", "x.c"}).options.optFlags.any());

    // Individual passes.
    {
        const OptimizationFlags &flags = parse({"--fold-constants", "x.c"}).options.optFlags;
        CHECK(flags.foldConstants);
        CHECK(!flags.eliminateUnreachableCode);
        CHECK(!flags.propagateCopies);
        CHECK(!flags.eliminateDeadStores);
        CHECK(flags.any());
    }
    {
        const OptimizationFlags &flags =
            parse({"--eliminate-unreachable-code", "x.c"}).options.optFlags;
        CHECK(!flags.foldConstants);
        CHECK(flags.eliminateUnreachableCode);
    }
    {
        const OptimizationFlags &flags = parse({"--propagate-copies", "x.c"}).options.optFlags;
        CHECK(!flags.foldConstants);
        CHECK(flags.propagateCopies);
    }
    {
        const OptimizationFlags &flags = parse({"--eliminate-dead-stores", "x.c"}).options.optFlags;
        CHECK(!flags.foldConstants);
        CHECK(flags.eliminateDeadStores);
    }

    // -O0 then a single pass: only that pass is on.
    {
        const OptimizationFlags &flags = parse({"-O0", "--fold-constants", "x.c"}).options.optFlags;
        CHECK(flags.foldConstants);
        CHECK(!flags.eliminateUnreachableCode);
        CHECK(!flags.propagateCopies);
        CHECK(!flags.eliminateDeadStores);
    }
}

// ============================================================
// -o
// ============================================================

static void test_output_option()
{
    CHECK(parse({"-o", "out", "x.c"}).options.outputPath == "out");
    CHECK(parse({"-oout", "x.c"}).options.outputPath == "out");
    CHECK(parse({"-o", "a b", "x.c"}).options.outputPath == "a b");

    // '-' is a valid output path (stdout with -S).
    CHECK(parse({"-S", "-o", "-", "x.c"}).options.outputPath == "-");

    const DriverParseResult missing = parse({"-o"});
    CHECK(!missing.ok());
    CHECK(missing.error.find("-o") != std::string::npos);

    const DriverParseResult empty = parse({"-o", "", "x.c"});
    CHECK(!empty.ok());
    CHECK(empty.error.find("-o") != std::string::npos);
}

// ============================================================
// -std=
// ============================================================

static void test_std_option()
{
    CHECK(parse({"-std=c89", "x.c"}).options.stdMode == CStandard::C89);
    CHECK(parse({"-std=c99", "x.c"}).options.stdMode == CStandard::C99);
    CHECK(parse({"-std=c11", "x.c"}).options.stdMode == CStandard::C11);
    CHECK(parse({"-std=c23", "x.c"}).options.stdMode == CStandard::C23);

    const DriverParseResult bad = parse({"-std=c++17", "x.c"});
    CHECK(!bad.ok());
    CHECK(bad.error.find("unrecognized") != std::string::npos);
}

// ============================================================
// --target
// ============================================================

static void test_target_option()
{
    CHECK(parse({"--target=x86_64-linux", "x.c"}).options.target == TargetTriple::X86_64Linux);
    CHECK(parse({"--target=aarch64-linux", "x.c"}).options.target == TargetTriple::AArch64Linux);
    CHECK(parse({"--target=aarch64-macos", "x.c"}).options.target == TargetTriple::AArch64MacOS);
    CHECK(parse({"--target", "x86_64-linux", "x.c"}).options.target == TargetTriple::X86_64Linux);
    CHECK(parse({"--target", "aarch64-linux", "x.c"}).options.target == TargetTriple::AArch64Linux);

    const DriverParseResult bad = parse({"--target=riscv64-linux", "x.c"});
    CHECK(!bad.ok());
    CHECK(bad.error.find("unrecognized") != std::string::npos);

    const DriverParseResult missing = parse({"--target"});
    CHECK(!missing.ok());

    // Triple names + implementation status.
    CHECK(targetTripleName(TargetTriple::X86_64Linux) == "x86_64-linux");
    CHECK(targetTripleName(TargetTriple::AArch64Linux) == "aarch64-linux");
    CHECK(targetTripleName(TargetTriple::AArch64MacOS) == "aarch64-macos");
    CHECK(isTargetImplemented(TargetTriple::X86_64Linux));
    CHECK(!isTargetImplemented(TargetTriple::AArch64Linux));
    CHECK(!isTargetImplemented(TargetTriple::AArch64MacOS));
}

// ============================================================
// -I
// ============================================================

static void test_include_option()
{
    CHECK(parse({"-I", "inc", "x.c"}).options.includeDirs.size() == 1);
    CHECK(parse({"-I", "inc", "x.c"}).options.includeDirs[0] == "inc");
    CHECK(parse({"-Iinc", "x.c"}).options.includeDirs.size() == 1);
    CHECK(parse({"-Iinc", "x.c"}).options.includeDirs[0] == "inc");

    const DriverParseResult r = parse({"-Ia", "-I", "b", "-Ic", "x.c"});
    CHECK(r.ok());
    CHECK(r.options.includeDirs.size() == 3);
    CHECK(r.options.includeDirs[0] == "a");
    CHECK(r.options.includeDirs[1] == "b");
    CHECK(r.options.includeDirs[2] == "c");

    const DriverParseResult missing = parse({"-I"});
    CHECK(!missing.ok());
    CHECK(missing.error.find("-I") != std::string::npos);
}

// ============================================================
// -D
// ============================================================

static void test_define_option()
{
    {
        const DriverParseResult r = parse({"-DFOO", "x.c"});
        CHECK(r.ok());
        CHECK(r.options.defines.size() == 1);
        CHECK(r.options.defines[0].name == "FOO");
        CHECK(r.options.defines[0].value == "1"); // default value
    }
    {
        const DriverParseResult r = parse({"-DFOO=42", "x.c"});
        CHECK(r.options.defines[0].name == "FOO");
        CHECK(r.options.defines[0].value == "42");
    }
    {
        const DriverParseResult r = parse({"-D", "BAR=hello", "x.c"});
        CHECK(r.options.defines[0].name == "BAR");
        CHECK(r.options.defines[0].value == "hello");
    }
    {
        // Empty value after '=' is kept as-is.
        const DriverParseResult r = parse({"-DBAZ=", "x.c"});
        CHECK(r.options.defines[0].name == "BAZ");
        CHECK(r.options.defines[0].value.empty());
    }
    {
        // Multiple defines keep their order, and interleaved -D/-U preserve order in macroActions.
        const DriverParseResult r = parse({"-DA=1", "-UA", "-DA=2", "-DB", "x.c"});
        CHECK(r.ok());
        CHECK(r.options.defines.size() == 3);
        CHECK(r.options.undefines.size() == 1);
        CHECK(r.options.macroActions.size() == 4);
        CHECK(r.options.macroActions[0].isDefine && r.options.macroActions[0].name == "A" &&
              r.options.macroActions[0].value == "1");
        CHECK(!r.options.macroActions[1].isDefine && r.options.macroActions[1].name == "A");
        CHECK(r.options.macroActions[2].isDefine && r.options.macroActions[2].name == "A" &&
              r.options.macroActions[2].value == "2");
        CHECK(r.options.macroActions[3].isDefine && r.options.macroActions[3].name == "B" &&
              r.options.macroActions[3].value == "1");
    }

    const DriverParseResult emptyName = parse({"-D=1", "x.c"});
    CHECK(!emptyName.ok());
    CHECK(emptyName.error.find("macro") != std::string::npos);

    const DriverParseResult missing = parse({"-D"});
    CHECK(!missing.ok());
    CHECK(missing.error.find("-D") != std::string::npos);
}

// ============================================================
// -L / -l
// ============================================================

static void test_link_options()
{
    {
        const DriverParseResult r = parse({"-L", "mylib", "x.c"});
        CHECK(r.options.linkFlags.size() == 1);
        CHECK(r.options.linkFlags[0] == "-Lmylib");
    }
    {
        const DriverParseResult r = parse({"-Lmylib", "x.c"});
        CHECK(r.options.linkFlags[0] == "-Lmylib");
    }
    {
        const DriverParseResult r = parse({"-l", "m", "x.c"});
        CHECK(r.options.linkFlags[0] == "-lm");
    }
    {
        const DriverParseResult r = parse({"-lm", "x.c"});
        CHECK(r.options.linkFlags[0] == "-lm");
    }
    {
        const DriverParseResult r = parse({"-L", "a", "-lb", "x.c"});
        CHECK(r.options.linkFlags.size() == 2);
        CHECK(r.options.linkFlags[0] == "-La");
        CHECK(r.options.linkFlags[1] == "-lb");
    }

    const DriverParseResult missing = parse({"-L"});
    CHECK(!missing.ok());
    CHECK(missing.error.find("-L") != std::string::npos);
}

// ============================================================
// Errors: unknown flags / multiple / missing inputs
// ============================================================

static void test_error_cases()
{
    const DriverParseResult unknown1 = parse({"--not-a-flag", "x.c"});
    CHECK(!unknown1.ok());
    CHECK(unknown1.error == "unrecognized option: --not-a-flag");

    const DriverParseResult unknown2 = parse({"-x", "x.c"});
    CHECK(!unknown2.ok());
    CHECK(unknown2.error == "unrecognized option: -x");

    const DriverParseResult multiple = parse({"a.c", "b.c"});
    CHECK(!multiple.ok());
    CHECK(multiple.error.find("multiple") != std::string::npos);

    const DriverParseResult none = parse({});
    CHECK(!none.ok());
    CHECK(none.error == "no input file specified");

    // A bare "-" is not treated as a flag (length 1), so it is a positional.
    const DriverParseResult dash = parse({"-"});
    CHECK(dash.ok());
    CHECK(dash.options.inputPath == "-");
}

// ============================================================
// defaultOutputPath
// ============================================================

static void test_default_output_path()
{
    DriverOptions opts;
    opts.inputPath = "/tmp/prog.c";

    opts.stage = DriverStage::EmitAsm;
    CHECK(defaultOutputPath(opts) == "/tmp/prog.s");
    opts.stage = DriverStage::CompileObject;
    CHECK(defaultOutputPath(opts) == "/tmp/prog.o");
    opts.stage = DriverStage::LinkExecutable;
    CHECK(defaultOutputPath(opts) == "/tmp/prog");

    // Input without a ".c" suffix is left alone apart from the extension.
    opts.inputPath = "prog";
    opts.stage = DriverStage::EmitAsm;
    CHECK(defaultOutputPath(opts) == "prog.s");

    // An explicit -o always wins.
    opts.outputPath = "custom.out";
    opts.stage = DriverStage::LinkExecutable;
    CHECK(defaultOutputPath(opts) == "custom.out");
    opts.stage = DriverStage::EmitAsm;
    CHECK(defaultOutputPath(opts) == "custom.out");
}

// ============================================================
// makeUniqueTempAsmPath
// ============================================================

static void test_unique_temp_paths()
{
    std::set<std::string> seen;
    for (int i = 0; i < 256; ++i)
        seen.insert(makeUniqueTempAsmPath());
    CHECK(seen.size() == 256); // no collisions within a process

    for (const std::string &path : seen)
    {
        CHECK(path.size() > 2);
        CHECK(path.compare(path.size() - 2, 2, ".s") == 0);
        CHECK(path.find(std::filesystem::temp_directory_path().string()) == 0);
    }
}

// ============================================================
// shellQuote
// ============================================================

static void test_shell_quote()
{
    CHECK(shellQuote("abc") == "'abc'");
    CHECK(shellQuote("") == "''");
    CHECK(shellQuote("a b") == "'a b'");
    CHECK(shellQuote("a'b") == "'a'\\''b'");
    CHECK(shellQuote("$(rm -rf /)") == "'$(rm -rf /)'");
    CHECK(shellQuote(";|&`") == "';|&`'");
}

// ============================================================
// Usage text
// ============================================================

static void test_usage()
{
    const std::string usage = driverUsage();
    CHECK(!usage.empty());
    CHECK(usage.find("cc89") != std::string::npos);
    CHECK(usage.find("-E") != std::string::npos);
    CHECK(usage.find("-S") != std::string::npos);
    CHECK(usage.find("-c") != std::string::npos);
    CHECK(usage.find("-O0") != std::string::npos);
    CHECK(usage.find("-std=") != std::string::npos);
    CHECK(usage.find("--target") != std::string::npos);
    CHECK(usage.find("-I") != std::string::npos);
    CHECK(usage.find("-D") != std::string::npos);
    CHECK(usage.find("-U") != std::string::npos);
    CHECK(usage.find("-L") != std::string::npos);
    CHECK(usage.find("-l") != std::string::npos);
    CHECK(usage.find("-o") != std::string::npos);
}

static void test_preprocess_and_undef_options()
{
    {
        const auto r = parseDriverArgs({"-E", "-DFOO=1", "-UBAR", "-U", "BAZ", "a.c"});
        CHECK(r.ok());
        CHECK(r.options.stage == DriverStage::Preprocess);
        CHECK(r.options.defines.size() == 1);
        CHECK(r.options.defines[0].name == "FOO");
        CHECK(r.options.defines[0].value == "1");
        CHECK(r.options.undefines.size() == 2);
        CHECK(r.options.undefines[0] == "BAR");
        CHECK(r.options.undefines[1] == "BAZ");
    }
    {
        const auto r = parseDriverArgs({"-U"});
        CHECK(!r.ok());
    }
}

// ============================================================
int main()
{
    std::cerr << "Driver CLI Test Suite" << std::endl;
    std::cerr << "=====================" << std::endl;

    test_defaults();
    test_stage_flags();
    test_help();
    test_optimization_flags();
    test_output_option();
    test_std_option();
    test_target_option();
    test_include_option();
    test_define_option();
    test_link_options();
    test_error_cases();
    test_default_output_path();
    test_unique_temp_paths();
    test_shell_quote();
    test_usage();
    test_preprocess_and_undef_options();

    std::cerr << "\n=====================" << std::endl;
    std::cerr << "Checks: " << (g_checks - g_failures) << "/" << g_checks << " passed\n";
    std::cerr << "Failed: " << g_failures << std::endl;

    return g_failures > 0 ? 1 : 0;
}