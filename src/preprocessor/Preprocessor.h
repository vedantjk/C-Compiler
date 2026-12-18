#pragma once

#include "driver/DriverOptions.h"
#include "preprocessor/PPToken.h"
#include "utils/diagnostic.h"

#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cc::pp
{

struct PPOptions
{
    std::vector<std::string> includeDirs;       // -I search paths, in order
    std::vector<std::string> systemIncludeDirs; // system <...> search paths
    std::vector<driver::MacroDefine> defines;   // -D definitions, in order
    std::vector<std::string> undefines;         // -U undefinitions, in order
    driver::TargetTriple target = driver::TargetTriple::X86_64Linux;
    driver::CStandard stdMode = driver::CStandard::C89;
    bool useBuiltinHeaders = true;
};

// Zero-dependency ISO C preprocessor implementing translation phases 1–4:
// line splicing, comment stripping, pp-tokenization, #include resolution,
// conditional compilation (#if/#ifdef/#ifndef/#elif/#else/#endif), object /
// function / variadic macro expansion with Dave Prosser hide-sets, # / ##
// operators, #undef, #error, #warning, #line, #pragma, and predefined macros.
class Preprocessor
{
    diag::DiagnosticEngine &diag_;
    PPOptions opts_;
    std::unordered_map<std::string, MacroDef> macros_;
    std::unordered_map<std::string, std::vector<std::optional<MacroDef>>> macroStacks_;
    std::unordered_set<std::string> pragmaOnceFiles_;
    int includeDepth_ = 0;
    int counter_ = 0;

    struct CondFrame
    {
        bool parentActive = true;
        bool thisActive = true;
        bool anyTaken = false;
        bool sawElse = false;
        int line = 1;
    };

    // --- Reporting ----------------------------------------------------------
    void error(int line, int col, const std::string &msg);

    // --- Predefined & CLI macros --------------------------------------------
    void initPredefinedMacros();
    void defineObjectMacro(const std::string &name, const std::string &value);

    // --- Phase 1–3: line splicing, comment stripping, pp-tokenization -------
    std::vector<PPToken> tokenize(const std::string &src, const std::string &filename,
                                  int startLine = 1);

    // --- Directive processing -----------------------------------------------
    void processFileTokens(const std::vector<PPToken> &tokens, const std::string &currentDir,
                           const std::string &currentFile, const std::string &physicalFileKey,
                           std::vector<PPToken> &out);
    void handleDirective(const std::vector<PPToken> &lineTokens, const std::string &currentDir,
                         const std::string &physicalFileKey, std::string &logicalFile,
                         int &lineDelta, std::vector<CondFrame> &condStack,
                         std::vector<PPToken> &out);
    void handleDefine(const std::vector<PPToken> &lineTokens);
    void handleUndef(const std::vector<PPToken> &lineTokens);
    void handleInclude(const std::vector<PPToken> &lineTokens, const std::string &currentDir,
                       std::vector<PPToken> &out);
    void handleLine(const std::vector<PPToken> &lineTokens, std::string &logicalFile,
                    int &lineDelta);
    void handlePragma(const std::vector<PPToken> &lineTokens, const std::string &physicalFileKey);

    // --- Builtin & filesystem #include resolution ---------------------------
    static std::optional<std::string> findBuiltinHeader(const std::string &name);
    std::optional<std::string> resolveIncludePath(const std::string &headerName, bool isAngled,
                                                  const std::string &currentDir) const;

    // --- Macro expansion (MacroExpander.cpp) --------------------------------
    std::vector<PPToken> expandTokens(const std::vector<PPToken> &input,
                                      bool allowMultilineArgs = true);
    void expandInto(std::deque<PPToken> &queue, std::vector<PPToken> &out, bool allowMultilineArgs);
    std::vector<PPToken> substituteArgs(const MacroDef &macro,
                                        const std::vector<std::vector<PPToken>> &args,
                                        const PPToken &callSite);
    PPToken stringify(const std::vector<PPToken> &argTokens, const PPToken &loc);
    std::vector<PPToken> applyTokenPasting(const std::vector<PPToken> &tokens, const PPToken &loc);
    PPToken pastePair(const PPToken &lhs, const PPToken &rhs, const PPToken &loc);

    // --- #if / #elif expression evaluator (ExprEval.cpp) --------------------
    bool evalIfCondition(const std::vector<PPToken> &exprTokens, int line, int col);
    std::vector<PPToken> prepareIfExprTokens(const std::vector<PPToken> &exprTokens);

  public:
    Preprocessor(diag::DiagnosticEngine &diag, PPOptions opts = {});

    std::vector<PPToken> preprocessToTokens(const std::string &source, const std::string &filename);
    std::string preprocess(const std::string &source, const std::string &filename);

    static std::string serialize(const std::vector<PPToken> &tokens);
};

} // namespace cc::pp
