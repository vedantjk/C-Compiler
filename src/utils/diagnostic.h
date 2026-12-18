#pragma once
#include <iostream>
#include <string>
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
    int line;
    int column;
};

struct Diagnostic
{
    DiagLevel level;
    Location location;
    std::string message;
};

class DiagnosticEngine
{
    std::vector<Diagnostic> errors;
    std::string filename;
    std::string source;

    std::string getLine(int n) const;

  public:
    DiagnosticEngine() = default;
    explicit DiagnosticEngine(std::string filename) : filename(std::move(filename)) {}
    DiagnosticEngine(std::string filename, std::string source)
        : filename(std::move(filename)), source(std::move(source))
    {
    }
    DiagnosticEngine(const DiagnosticEngine &) = delete;
    DiagnosticEngine &operator=(const DiagnosticEngine &) = delete;
    void report(DiagLevel level, Location loc, std::string msg);
    bool hasErrors() const;
    size_t errorCount() const { return errors.size(); }
    const std::vector<Diagnostic> &getErrors() const { return errors; }
    void print();
};

} // namespace cc::diag