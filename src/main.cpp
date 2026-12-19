#include "ast/ASTNodes/Program.h"
#include "ast/visitors/ASTDebugPrinter.h"
#include "codegen/ABI.h"
#include "codegen/AsmWriter.h"
#include "codegen/ast/visitors/codegenASTPrinter.h"
#include "codegen/codegen.h"
#include "driver/DriverOptions.h"
#include "lexer/lexer.h"
#include "parser/parser.h"
#include "preprocessor/Preprocessor.h"
#include "semanticanalyzer/SemanticAnalyzer.h"
#include "tacky/Pass.h"
#include "tacky/ast/visitors/TackyDebugPrinter.h"
#include "tacky/tacky.h"
#include <cstdio>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

static const std::string PRELUDE_SOURCE = "void *malloc(unsigned long size);\n"
                                          "void free(void *p);\n"
                                          "int printf(char *fmt, ...);\n"
                                          "int scanf(char *fmt, ...);\n";

// RAII: removes a temporary file when it goes out of scope, so the assembly
// handed to gcc for -c / link never lingers (even on early return).
class TempFileGuard
{
  public:
    explicit TempFileGuard(std::string path) : path_(std::move(path)) {}
    TempFileGuard(const TempFileGuard &) = delete;
    TempFileGuard &operator=(const TempFileGuard &) = delete;
    ~TempFileGuard()
    {
        if (!path_.empty())
            std::remove(path_.c_str());
    }

  private:
    std::string path_;
};

static int run(const cc::driver::DriverOptions &opts)
{
    using namespace cc;
    using namespace cc::ast;
    using namespace cc::codegen;
    using namespace cc::driver;
    using namespace cc::lexer;
    using namespace cc::parser;
    using namespace cc::sema;
    using namespace cc::tacky;
    using namespace cc::types;

    const std::string &inputSourcePath = opts.inputPath;

    std::ifstream inputFile(inputSourcePath);
    if (!inputFile.is_open())
    {
        throw std::runtime_error("Failed to open file: " + inputSourcePath);
    }

    std::stringstream buffer;
    buffer << inputFile.rdbuf();
    inputFile.close();

    const std::string originalSource = buffer.str();

    cc::pp::PPOptions ppOpts;
    ppOpts.includeDirs = opts.includeDirs;
    ppOpts.macroActions = opts.macroActions;
    ppOpts.target = opts.target;
    ppOpts.stdMode = opts.stdMode;
    ppOpts.emitLineMarkers = (opts.stage != DriverStage::Preprocess);

    diag::DiagnosticEngine diagnosticEngine{inputSourcePath, originalSource};
    cc::pp::Preprocessor preprocessor{diagnosticEngine, std::move(ppOpts)};
    const std::string preprocessedText = preprocessor.preprocess(originalSource, inputSourcePath);

    if (diagnosticEngine.hasErrors())
    {
        diagnosticEngine.print();
        return 1;
    }

    if (opts.stage == DriverStage::Preprocess)
    {
        if (diagnosticEngine.hasWarnings())
            diagnosticEngine.print();
        if (opts.outputPath.empty() || opts.outputPath == "-")
        {
            std::cout << preprocessedText;
            return 0;
        }
        std::ofstream ppOut(opts.outputPath);
        if (!ppOut.is_open())
            throw std::runtime_error("failed to write preprocessed output: " + opts.outputPath);
        ppOut << preprocessedText;
        ppOut.close();
        return 0;
    }

    Lexer lexer{preprocessedText, diagnosticEngine, /*allowPreprocessorDirectives=*/false};
    auto tokens = lexer.generateTokens();

    if (diagnosticEngine.hasErrors())
    {
        diagnosticEngine.print();
        return 1;
    }

    if (opts.stage == DriverStage::Lex)
    {
        if (diagnosticEngine.hasWarnings())
            diagnosticEngine.print();
        for (const auto &token : tokens)
            std::cout << token.toString() << "\n";
        return 0;
    }

    Parser parser{tokens, diagnosticEngine};
    auto p = parser.ParseProgram();

    if (diagnosticEngine.hasErrors())
    {
        diagnosticEngine.print();
        return 1;
    }

    ASTDebugPrinter dbg(std::cout);

    if (opts.stage == DriverStage::Parse)
    {
        if (diagnosticEngine.hasWarnings())
            diagnosticEngine.print();
        if (opts.debugAST)
            dbg.print(*p);
        return 0;
    }

    // Validate and every later stage needs the prelude + semantic analysis.
    {
        diag::DiagnosticEngine preludeDiag{"<prelude>"};
        Lexer preludeLexer{PRELUDE_SOURCE, preludeDiag};
        Parser preludeParser{preludeLexer.generateTokens(), preludeDiag};
        auto preludeProgram = preludeParser.ParseProgram();
        p->nodes.insert(p->nodes.begin(), std::make_move_iterator(preludeProgram->nodes.begin()),
                        std::make_move_iterator(preludeProgram->nodes.end()));

        TypeContext typeCtx;
        SemanticAnalyzer semanticAnalyzer{diagnosticEngine, typeCtx};
        semanticAnalyzer.validate(*p);
        if (diagnosticEngine.hasErrors())
        {
            diagnosticEngine.print();
            return 1;
        }
        if (diagnosticEngine.hasWarnings())
            diagnosticEngine.print();
        if (opts.debugAST)
            dbg.print(*p);

        if (opts.stage == DriverStage::Validate)
            return 0;

        TackyDriver tackyDriver{typeCtx};
        auto tackyProg = tackyDriver.tacky(*p);

        verify(*tackyProg);
        optimize(*tackyProg, opts.optFlags);

        if (opts.stage == DriverStage::Tacky)
        {
            TackyDebugPrinter(std::cout).print(*tackyProg);
            return 0;
        }

        // From here on we emit real x86-64 assembly, so the target must exist.
        if (!isTargetImplemented(opts.target))
        {
            std::cerr << "cc89: error: target '" << targetTripleName(opts.target)
                      << "' is not implemented yet\n";
            return 1;
        }

        SysVx86_64ABI sysVAbi;
        codegenDriver driver{sysVAbi, typeCtx};
        auto cgProgram = driver.codegen(*tackyProg);

        std::ostringstream asmBuffer;
        SysVAsmWriter sysv;
        codegenASTPrinter(asmBuffer, sysv).print(*cgProgram);

        if (opts.stage == DriverStage::Codegen)
        {
            // --codegen: emit assembly to stdout (the test harness captures this).
            std::cout << asmBuffer.str();
            return 0;
        }

        if (opts.stage == DriverStage::EmitAsm)
        {
            // -S: write the assembly to the output path ('-o -' means stdout).
            if (opts.outputPath == "-")
            {
                std::cout << asmBuffer.str();
                return 0;
            }
            const std::string asmPath = defaultOutputPath(opts);
            std::ofstream asmOut(asmPath);
            if (!asmOut.is_open())
                throw std::runtime_error("failed to write assembly: " + asmPath);
            asmOut << asmBuffer.str();
            asmOut.close();
            return 0;
        }

        // CompileObject (-c) / LinkExecutable (default): assemble the generated
        // assembly from a unique temp file so parallel compiles never collide,
        // then hand it to gcc. The guard removes the temp file on scope exit.
        const std::string tmpAsmPath = makeUniqueTempAsmPath();
        TempFileGuard tempAsmGuard(tmpAsmPath);

        std::ofstream asmOut(tmpAsmPath);
        if (!asmOut.is_open())
            throw std::runtime_error("failed to write assembly: " + tmpAsmPath);
        asmOut << asmBuffer.str();
        asmOut.close();

        std::string command = "gcc";
        if (opts.stage == DriverStage::CompileObject)
            command += " -c";
        command += " " + shellQuote(tmpAsmPath) + " -o " + shellQuote(defaultOutputPath(opts));
        // -L/-l are link-time-only options, so only the link step (not
        // `gcc -c`) may receive them.
        if (opts.stage == DriverStage::LinkExecutable)
            for (const std::string &flag : opts.linkFlags)
                command += " " + shellQuote(flag);

        const int gccStatus = std::system(command.c_str());
        if (gccStatus != 0)
        {
            std::cerr << "assemble/link step failed: " << command << "\n";
            return 1;
        }
        return 0;
    }
}

int main(int argc, char **argv)
{
    std::vector<std::string> args;
    if (argc > 1)
        args.reserve(static_cast<size_t>(argc - 1));
    for (int i = 1; i < argc; ++i)
        args.emplace_back(argv[i]);

    const cc::driver::DriverParseResult parsed = cc::driver::parseDriverArgs(args);
    if (parsed.showHelp)
    {
        std::cout << cc::driver::driverUsage();
        return 0;
    }
    if (!parsed.ok())
    {
        std::cerr << "cc89: error: " << parsed.error << "\n";
        return 1;
    }

    try
    {
        return run(parsed.options);
    }
    catch (const std::exception &e)
    {
        std::cerr << parsed.options.inputPath << ": error: " << e.what() << "\n";
        return 1;
    }
}
