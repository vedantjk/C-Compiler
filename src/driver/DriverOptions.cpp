#include "driver/DriverOptions.h"

#include <atomic>
#include <filesystem>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

namespace cc::driver
{
using namespace cc::tacky;

namespace
{

int currentPid()
{
#ifdef _WIN32
    return static_cast<int>(_getpid());
#else
    return static_cast<int>(::getpid());
#endif
}

bool parseStandardName(const std::string &name, CStandard &out)
{
    if (name == "c89")
        out = CStandard::C89;
    else if (name == "c99")
        out = CStandard::C99;
    else if (name == "c11")
        out = CStandard::C11;
    else if (name == "c23")
        out = CStandard::C23;
    else
        return false;
    return true;
}

bool parseTargetName(const std::string &name, TargetTriple &out)
{
    if (name == "x86_64-linux")
        out = TargetTriple::X86_64Linux;
    else if (name == "aarch64-linux")
        out = TargetTriple::AArch64Linux;
    else if (name == "aarch64-macos")
        out = TargetTriple::AArch64MacOS;
    else
        return false;
    return true;
}

void setAllOptimizations(OptimizationFlags &flags)
{
    flags.foldConstants = flags.eliminateUnreachableCode = flags.propagateCopies =
        flags.eliminateDeadStores = true;
}

void clearAllOptimizations(OptimizationFlags &flags)
{
    flags.foldConstants = flags.eliminateUnreachableCode = flags.propagateCopies =
        flags.eliminateDeadStores = false;
}

} // namespace

DriverParseResult parseDriverArgs(const std::vector<std::string> &args)
{
    DriverParseResult result;
    DriverOptions &opts = result.options;
    bool sawInput = false;

    for (size_t i = 0; i < args.size(); ++i)
    {
        const std::string &a = args[i];

        // Help.
        if (a == "-h" || a == "--help")
        {
            result.showHelp = true;
            continue;
        }

        // Legacy/debug stage flags (kept compatible with tools/tt.py).
        if (a == "--lex")
        {
            opts.stage = DriverStage::Lex;
            continue;
        }
        if (a == "--parse")
        {
            opts.stage = DriverStage::Parse;
            continue;
        }
        if (a == "--validate")
        {
            opts.stage = DriverStage::Validate;
            continue;
        }
        if (a == "--tacky")
        {
            opts.stage = DriverStage::Tacky;
            continue;
        }
        if (a == "--codegen")
        {
            opts.stage = DriverStage::Codegen;
            continue;
        }
        if (a == "--compile")
        {
            opts.stage = DriverStage::LinkExecutable;
            continue;
        }
        if (a == "--debugAST")
        {
            opts.debugAST = true;
            continue;
        }

        // Standard driver stages.
        if (a == "-E")
        {
            opts.stage = DriverStage::Preprocess;
            continue;
        }
        if (a == "-S")
        {
            opts.stage = DriverStage::EmitAsm;
            continue;
        }
        if (a == "-c")
        {
            opts.stage = DriverStage::CompileObject;
            continue;
        }

        // Optimization flags. -O0 clears; -O / -O1 / -O2 / --optimize enable
        // all four. Applied in order, so the last -O* on the command line wins.
        if (a == "-O0")
        {
            clearAllOptimizations(opts.optFlags);
            continue;
        }
        if (a == "-O" || a == "-O1" || a == "-O2" || a == "--optimize")
        {
            setAllOptimizations(opts.optFlags);
            continue;
        }
        if (a == "--fold-constants")
        {
            opts.optFlags.foldConstants = true;
            continue;
        }
        if (a == "--eliminate-unreachable-code")
        {
            opts.optFlags.eliminateUnreachableCode = true;
            continue;
        }
        if (a == "--propagate-copies")
        {
            opts.optFlags.propagateCopies = true;
            continue;
        }
        if (a == "--eliminate-dead-stores")
        {
            opts.optFlags.eliminateDeadStores = true;
            continue;
        }

        // -o <path> and -o<path>.
        if (a == "-o" || (a.size() > 2 && a.compare(0, 2, "-o") == 0))
        {
            std::string path;
            if (a == "-o")
            {
                if (i + 1 >= args.size() || args[i + 1].empty())
                {
                    result.error = "-o requires an argument";
                    return result;
                }
                path = args[++i];
            }
            else
            {
                path = a.substr(2);
            }
            opts.outputPath = path;
            continue;
        }

        // -std=c89|c99|c11|c23.
        if (a.rfind("-std=", 0) == 0)
        {
            CStandard standard;
            if (!parseStandardName(a.substr(5), standard))
            {
                result.error = "unrecognized C standard: " + a.substr(5);
                return result;
            }
            opts.stdMode = standard;
            continue;
        }

        // --target <triple> and --target=<triple>.
        if (a == "--target" || a.rfind("--target=", 0) == 0)
        {
            std::string triple;
            if (a == "--target")
            {
                if (i + 1 >= args.size() || args[i + 1].empty())
                {
                    result.error = "--target requires an argument";
                    return result;
                }
                triple = args[++i];
            }
            else
            {
                triple = a.substr(9);
            }
            TargetTriple target;
            if (!parseTargetName(triple, target))
            {
                result.error = "unrecognized target: " + triple;
                return result;
            }
            opts.target = target;
            continue;
        }

        // -I <dir> and -I<dir>.
        if (a == "-I" || (a.size() > 2 && a.compare(0, 2, "-I") == 0))
        {
            std::string dir;
            if (a == "-I")
            {
                if (i + 1 >= args.size())
                {
                    result.error = "-I requires an argument";
                    return result;
                }
                dir = args[++i];
            }
            else
            {
                dir = a.substr(2);
            }
            opts.includeDirs.push_back(dir);
            continue;
        }

        // -D <name>[=<value>] and -D<name>[=<value>]; no '=' defaults to "1".
        if (a == "-D" || (a.size() > 2 && a.compare(0, 2, "-D") == 0))
        {
            std::string body;
            if (a == "-D")
            {
                if (i + 1 >= args.size())
                {
                    result.error = "-D requires an argument";
                    return result;
                }
                body = args[++i];
            }
            else
            {
                body = a.substr(2);
            }
            const size_t eq = body.find('=');
            MacroDefine def;
            def.name = body.substr(0, eq);
            if (def.name.empty())
            {
                result.error = "empty macro name in -D option";
                return result;
            }
            def.value = eq == std::string::npos ? "1" : body.substr(eq + 1);
            opts.macroActions.push_back(MacroAction{true, def.name, def.value});
            opts.defines.push_back(std::move(def));
            continue;
        }

        // -U <name> and -U<name>.
        if (a == "-U" || (a.size() > 2 && a.compare(0, 2, "-U") == 0))
        {
            std::string name;
            if (a == "-U")
            {
                if (i + 1 >= args.size())
                {
                    result.error = "-U requires an argument";
                    return result;
                }
                name = args[++i];
            }
            else
            {
                name = a.substr(2);
            }
            if (name.empty())
            {
                result.error = "empty macro name in -U option";
                return result;
            }
            opts.macroActions.push_back(MacroAction{false, name, ""});
            opts.undefines.push_back(std::move(name));
            continue;
        }

        // -L <dir> / -L<dir> and -l <lib> / -l<lib>: stored in gcc form.
        if (a == "-L" || (a.size() > 2 && a.compare(0, 2, "-L") == 0))
        {
            std::string dir;
            if (a == "-L")
            {
                if (i + 1 >= args.size())
                {
                    result.error = "-L requires an argument";
                    return result;
                }
                dir = args[++i];
            }
            else
            {
                dir = a.substr(2);
            }
            opts.linkFlags.push_back("-L" + dir);
            continue;
        }
        if (a == "-l" || (a.size() > 2 && a.compare(0, 2, "-l") == 0))
        {
            std::string lib;
            if (a == "-l")
            {
                if (i + 1 >= args.size())
                {
                    result.error = "-l requires an argument";
                    return result;
                }
                lib = args[++i];
            }
            else
            {
                lib = a.substr(2);
            }
            opts.linkFlags.push_back("-l" + lib);
            continue;
        }

        // Anything else starting with '-' is an unrecognized flag.
        if (a.size() > 1 && a[0] == '-')
        {
            result.error = "unrecognized option: " + a;
            return result;
        }

        // Positional argument: the input file. Only one is supported.
        if (sawInput)
        {
            result.error = "multiple input files specified";
            return result;
        }
        opts.inputPath = a;
        sawInput = true;
    }

    if (!result.showHelp && !sawInput)
        result.error = "no input file specified";
    return result;
}

std::string defaultOutputPath(const DriverOptions &opts)
{
    if (!opts.outputPath.empty())
        return opts.outputPath;
    std::string base = opts.inputPath;
    if (base.size() > 2 && base.compare(base.size() - 2, 2, ".c") == 0)
        base.erase(base.size() - 2);
    switch (opts.stage)
    {
    case DriverStage::EmitAsm:
        return base + ".s";
    case DriverStage::CompileObject:
        return base + ".o";
    case DriverStage::LinkExecutable:
    default:
        return base;
    }
}

std::string targetTripleName(TargetTriple t)
{
    switch (t)
    {
    case TargetTriple::X86_64Linux:
        return "x86_64-linux";
    case TargetTriple::AArch64Linux:
        return "aarch64-linux";
    case TargetTriple::AArch64MacOS:
        return "aarch64-macos";
    }
    return "unknown";
}

bool isTargetImplemented(TargetTriple t) { return t == TargetTriple::X86_64Linux; }

std::string makeUniqueTempAsmPath()
{
    static std::atomic<unsigned long long> counter{0};
    const unsigned long long n = counter.fetch_add(1, std::memory_order_relaxed);

    std::random_device randomDevice;
    std::mt19937_64 generator(static_cast<unsigned long long>(randomDevice()) ^
                              (static_cast<unsigned long long>(randomDevice()) << 17) ^
                              (n * 0x9E3779B97F4A7C15ull) ^
                              static_cast<unsigned long long>(currentPid()));

    std::ostringstream name;
    name << "cc89-" << currentPid() << '-' << n << '-' << std::hex << generator();
    return (std::filesystem::temp_directory_path() / (name.str() + ".s")).string();
}

std::string shellQuote(const std::string &arg)
{
    std::string quoted;
    quoted.reserve(arg.size() + 2);
    quoted += '\'';
    for (char c : arg)
    {
        if (c == '\'')
            quoted += "'\\''"; // end quote, escaped quote, restart quote
        else
            quoted += c;
    }
    quoted += '\'';
    return quoted;
}

std::string driverUsage()
{
    return R"(Usage: cc89 [options] <input.c>

Stages:
  -E                  Preprocess only; emit preprocessed C to stdout (or -o)
  -S                  Compile to assembly and stop (write to .s; -o - for stdout)
  -c                  Compile and assemble to an object file, do not link
  --compile           Full pipeline: assemble + link with gcc into an executable (default)
  --lex               Lex only; print tokens (debug)
  --parse             Lex + parse (debug)
  --validate          Lex + parse + semantic analysis (debug)
  --tacky             Stop after TACKY IR; print the optimized IR (debug)
  --codegen           Stop after codegen; print assembly to stdout (debug)

Language & target:
  -std=c89|c99|c11|c23
                      C standard to assume (default c89)
  --target <triple>   Target triple: x86_64-linux (default), aarch64-linux,
  --target=<triple>   aarch64-macos. Only x86_64-linux is implemented today.

Optimization:
  -O0                 Disable all optimizations (default)
  -O, -O1, -O2        Enable all optimizations (the last -O* flag wins)
  --optimize          Alias for -O2
  --fold-constants               Enable only constant folding
  --eliminate-unreachable-code   Enable only unreachable-code elimination
  --propagate-copies             Enable only copy propagation
  --eliminate-dead-stores        Enable only dead-store elimination

Input / output / linking:
  -o <path>           Write output to <path> ('-' means stdout with -S)
  -I <dir>            Add <dir> to the search path for #include (repeatable)
  -D <name>[=<value>] Define a preprocessor macro (repeatable)
  -U <name>           Undefine a preprocessor macro (repeatable)
  -L <dir>            Pass -L<dir> through to the linker (repeatable)
  -l <lib>            Pass -l<lib> through to the linker (repeatable, e.g. -lm)

Other:
  --debugAST          Print the AST after parse / validate
  -h, --help          Show this help and exit
)";
}

} // namespace cc::driver
