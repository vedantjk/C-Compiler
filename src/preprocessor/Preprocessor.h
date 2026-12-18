#pragma once

#include "driver/DriverOptions.h"
#include "preprocessor/PPToken.h"
#include "utils/diagnostic.h"

#include <cstddef>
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
    std::vector<driver::MacroDefine> defines;   // -D definitions (used if macroActions is empty)
    std::vector<std::string> undefines;         // -U undefinitions (used if macroActions is empty)
    std::vector<driver::MacroAction> macroActions; // ordered interleaved -D / -U actions
    driver::TargetTriple target = driver::TargetTriple::X86_64Linux;
    driver::CStandard stdMode = driver::CStandard::C89;
    bool useBuiltinHeaders = true;
};

// Zero-dependency ISO C preprocessor implementing translation phases 1–4:
// line splicing, comment stripping, pp-tokenization, #include resolution,
// conditional compilation (#if/#ifdef/#ifndef/#elif/#else/#endif), object /
// function / variadic macro expansion with Dave Prosser hide-sets, # / ##
// operators, #undef, #error, #warning, #line, #pragma, and predefined macros.
// Each Preprocessor instance maintains macro, pragma-once, and __COUNTER__
// state for a single translation unit.
class Preprocessor
{
    diag::DiagnosticEngine &diag_;
    PPOptions opts_;
    std::unordered_map<std::string, MacroDef> macros_;
    std::unordered_map<std::string, std::vector<std::optional<MacroDef>>> macroStacks_;
    std::unordered_set<std::string> pragmaOnceFiles_;
    std::unordered_map<std::string, SharedFileName> fileInternPool_;
    int includeDepth_ = 0;
    int expandDepth_ = 0;
    size_t expansionSteps_ = 0;
    size_t expansionTokensProduced_ = 0;
    bool fatalAborted_ = false;
    int counter_ = 0;

    struct CondFrame
    {
        bool parentActive = true;
        bool thisActive = true;
        bool anyTaken = false;
        bool sawElse = false;
        int64_t line = 1;
    };

    // --- Reporting & helpers ------------------------------------------------
    void error(int64_t line, int col, const std::string &msg);
    SharedFileName internFile(const std::string &name);
    bool isPlainCharUnsigned() const;

    // --- Predefined & CLI macros --------------------------------------------
    void initPredefinedMacros();
    void defineObjectMacro(const std::string &name, const std::string &value);
    void applyCliDefine(const std::string &name, const std::string &value);
    void applyCliUndef(const std::string &name);

    // --- Phase 1–3: line splicing, comment stripping, pp-tokenization -------
    std::vector<PPToken> tokenize(const std::string &src, const std::string &filename,
                                  int64_t startLine = 1, bool suppressErrors = false);

    // --- Directive processing -----------------------------------------------
    void processFileTokens(const std::vector<PPToken> &tokens, const std::string &currentDir,
                           const std::string &currentFile, const std::string &physicalFileKey,
                           std::vector<PPToken> &out);
    void handleDirective(const std::vector<PPToken> &lineTokens, int64_t physLine,
                         const std::string &currentDir, const std::string &physicalFileKey,
                         SharedFileName &logicalFile, int64_t &lineDelta,
                         std::vector<CondFrame> &condStack, std::vector<PPToken> &out);
    void handleDefine(const std::vector<PPToken> &lineTokens);
    void handleUndef(const std::vector<PPToken> &lineTokens);
    void handleInclude(const std::vector<PPToken> &lineTokens, const std::string &currentDir,
                       std::vector<PPToken> &out);
    void handleLine(const std::vector<PPToken> &lineTokens, int64_t physLine,
                    SharedFileName &logicalFile, int64_t &lineDelta);
    void handlePragma(const std::vector<PPToken> &lineTokens, const std::string &physicalFileKey);

    // --- Builtin & filesystem #include resolution ---------------------------
    static std::optional<std::string> findBuiltinHeader(const std::string &name);
    std::optional<std::string> resolveIncludePath(const std::string &headerName, bool isAngled,
                                                  const std::string &currentDir) const;

    // --- Macro expansion (MacroExpander.cpp) --------------------------------
    std::vector<PPToken> expandTokens(const std::vector<PPToken> &input,
                                      bool allowMultilineArgs = true, bool inIfExpr = false);
    void expandInto(std::deque<PPToken> &queue, std::vector<PPToken> &out, bool allowMultilineArgs,
                    bool inIfExpr = false);
    std::vector<PPToken> substituteArgs(const MacroDef &macro,
                                        const std::vector<std::vector<PPToken>> &args,
                                        const PPToken &callSite, bool inIfExpr);
    PPToken stringify(const std::vector<PPToken> &argTokens, const PPToken &loc);
    std::vector<PPToken> applyTokenPasting(const std::vector<PPToken> &tokens, const PPToken &loc);
    PPToken pastePair(const PPToken &lhs, const PPToken &rhs, const PPToken &loc);

    // --- #if / #elif expression evaluator (ExprEval.cpp) --------------------
    bool evalIfCondition(const std::vector<PPToken> &exprTokens, int64_t line, int col);
    std::vector<PPToken> prepareIfExprTokens(const std::vector<PPToken> &exprTokens);

  public:
    Preprocessor(diag::DiagnosticEngine &diag, PPOptions opts = {});

    std::vector<PPToken> preprocessToTokens(const std::string &source, const std::string &filename);
    std::string preprocess(const std::string &source, const std::string &filename);

    static std::string serialize(const std::vector<PPToken> &tokens);
};

} // namespace cc::pp
