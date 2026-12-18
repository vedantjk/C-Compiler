#pragma once

// Command-line parsing for the cc89 compiler driver (Issue #2).
//
// Deliberately lightweight: this header only pulls in tacky::OptimizationFlags (four
// bools), not any of the TACKY/codegen machinery, so driver tests can link it
// standalone without the rest of the compiler.

#include "tacky/OptimizationFlags.h"

#include <string>
#include <vector>

namespace cc::driver
{

// Pipeline stages, in execution order. Lex..Tacky stop early after printing
// an intermediate result (debug aids kept 100% compatible with tools/tt.py);
// EmitAsm / CompileObject / LinkExecutable drive gcc to produce real outputs.
enum class DriverStage
{
    Preprocess,    // -E: preprocess only; print preprocessed C to stdout (or -o)
    Lex,           // --lex: lex only; print tokens
    Parse,         // --parse: lex + parse
    Validate,      // --validate: lex + parse + semantic analysis
    Tacky,         // --tacky: + TACKY IR (post-optimization), printed to stdout
    Codegen,       // --codegen: + codegen; print assembly to stdout
    EmitAsm,       // -S: write assembly to a file ('-o -' means stdout)
    CompileObject, // -c: assemble to an object file with gcc
    LinkExecutable // --compile (default): assemble + link with gcc
};

// The -std= dialect. cc89 is C89-first, so the default is C89; the preprocessor
// uses this for __STDC_VERSION__ and standard-mode behavior.
enum class CStandard
{
    C89,
    C99,
    C11,
    C23
};

// --target= triples. Only X86_64Linux has codegen today; isTargetImplemented()
// reports that, and the driver rejects the others before codegen starts.
enum class TargetTriple
{
    X86_64Linux, // default
    AArch64Linux,
    AArch64MacOS
};

// A -D<name>[=<value>] macro definition passed to the preprocessor.
struct MacroDefine
{
    std::string name;
    std::string value;
};

// Ordered -D / -U preprocessor macro action preserving CLI sequence.
struct MacroAction
{
    bool isDefine = true; // true for -D, false for -U
    std::string name;
    std::string value; // used when isDefine == true
};

// Fully-parsed command line.
struct DriverOptions
{
    DriverStage stage = DriverStage::LinkExecutable;
    CStandard stdMode = CStandard::C89;
    TargetTriple target = TargetTriple::X86_64Linux;
    tacky::OptimizationFlags optFlags;
    bool debugAST = false;
    std::string inputPath;                 // positional input file (required unless --help)
    std::string outputPath;                // -o argument; "" means derive from inputPath
    std::vector<std::string> includeDirs;  // -I directories, in order
    std::vector<MacroDefine> defines;      // -D macros, in order
    std::vector<std::string> undefines;    // -U macro undefinitions, in order
    std::vector<MacroAction> macroActions; // interleaved -D/-U actions, in exact CLI order
    std::vector<std::string> linkFlags;    // -L/-l entries, already in gcc form ("-Lfoo")
};

// Result of parseDriverArgs: either usable options, or an error message
// (showHelp may also be set, and takes precedence in main()).
struct DriverParseResult
{
    DriverOptions options;
    std::string error; // non-empty => parsing failed
    bool showHelp = false;

    bool ok() const { return error.empty(); }
};

// Parse arguments excluding argv[0]. See driverUsage() for the full flag set.
DriverParseResult parseDriverArgs(const std::vector<std::string> &args);

// Output path for a stage: opts.outputPath if non-empty, otherwise inputPath
// with a trailing ".c" stripped, plus the stage's extension (.s for EmitAsm,
// .o for CompileObject, none for LinkExecutable).
std::string defaultOutputPath(const DriverOptions &opts);

// Canonical spelling of a target triple (for diagnostics / usage text).
std::string targetTripleName(TargetTriple t);

// Whether codegen actually supports a target today (only x86_64-linux).
bool isTargetImplemented(TargetTriple t);

// A collision-free temporary .s path in the system temp directory, combining
// PID, an atomic counter and random hex so parallel compiles never collide.
// Ends in ".s".
std::string makeUniqueTempAsmPath();

// POSIX-shell-quote <arg> (single quotes, '\'' escaping) for safe inclusion
// in a gcc command line.
std::string shellQuote(const std::string &arg);

// Text of the -h / --help usage message.
std::string driverUsage();

} // namespace cc::driver
