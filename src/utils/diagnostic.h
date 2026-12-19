#pragma once
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

namespace cc::diag
{

inline constexpr int TAB_WIDTH = 4;

enum class DiagLevel
{
    PREPROCESSOR,
    LEXER,
    PARSER,
    SEMANTIC
};

enum class Severity
{
    Error,
    Warning
};

inline const char *to_string(DiagLevel level)
{
    switch (level)
    {
    case DiagLevel::PREPROCESSOR:
        return "Preprocessor";
    case DiagLevel::LEXER:
        return "Lexer";
    case DiagLevel::PARSER:
        return "Parser";
    case DiagLevel::SEMANTIC:
        return "Semantic";
    }
    return "Unknown";
}

struct Location
{
    int line = 1;
    int column = 1;
    std::string file; // empty => DiagnosticEngine's primary filename
};

struct Diagnostic
{
    DiagLevel level;
    Location location;
    std::string message;
    Severity severity = Severity::Error;
};

class DiagnosticEngine
{
    std::vector<Diagnostic> diagnostics;
    std::vector<Diagnostic> errors;
    std::vector<Diagnostic> warnings;
    std::string filename;
    std::string source;
    std::unordered_map<std::string, std::string> fileSources;

    static std::string getLineFromSource(const std::string &src, int n);

  public:
    DiagnosticEngine() = default;
    explicit DiagnosticEngine(std::string filename) : filename(std::move(filename)) {}
    DiagnosticEngine(std::string filename, std::string source)
        : filename(std::move(filename)), source(std::move(source))
    {
        if (!this->filename.empty() && !this->source.empty())
            fileSources[this->filename] = this->source;
    }
    DiagnosticEngine(const DiagnosticEngine &) = delete;
    DiagnosticEngine &operator=(const DiagnosticEngine &) = delete;

    void registerSource(const std::string &file, const std::string &src);
    void report(DiagLevel level, Location loc, std::string msg,
                Severity severity = Severity::Error);
    void warn(DiagLevel level, Location loc, std::string msg);

    bool hasErrors() const;
    bool hasWarnings() const;
    size_t errorCount() const { return errors.size(); }
    size_t warningCount() const { return warnings.size(); }
    const std::vector<Diagnostic> &getErrors() const { return errors; }
    const std::vector<Diagnostic> &getWarnings() const { return warnings; }
    const std::vector<Diagnostic> &getDiagnostics() const { return diagnostics; }
    void print(std::ostream &os = std::cerr) const;
};

} // namespace cc::diag
