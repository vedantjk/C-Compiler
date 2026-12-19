#pragma once

#include "../utils/diagnostic.h"
#include "token.h"
#include <cctype>
#include <iostream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace cc::lexer
{

class Lexer
{
    std::string input;
    std::vector<Token> tokens;
    diag::DiagnosticEngine &diagnosticEngine;

    int start = 0;
    int current = 0;
    int line = 1;
    int col = 1;
    bool atBOL = true;
    bool allowPreprocessorDirectives = true;
    std::shared_ptr<const std::string> currentFile;
    std::unordered_map<std::string, std::shared_ptr<const std::string>> fileInternPool;

    static std::unordered_map<std::string, TokenType> keywords;

    std::shared_ptr<const std::string> internFile(const std::string &name);

  public:
    Lexer(std::string input, diag::DiagnosticEngine &diagnosticEngine,
          bool allowPreprocessorDirectives = true)
        : input(std::move(input)), diagnosticEngine(diagnosticEngine),
          allowPreprocessorDirectives(allowPreprocessorDirectives)
    {
    }

    // ============================================================
    // Utility helpers — cursor advance, peek, match, error reporting
    // ============================================================

    void addToken(TokenType token);

    bool isAtEnd() const;

    char advance();

    void error(int line, int col, std::string error_message);

    bool match(char expected);

    char peek() const;

    char peekNext() const;

    static bool isValidEscape(char c);

    // ============================================================
    // Token scanners — invoked once the leading char(s) identify the token kind
    // ============================================================

    void string();

    void number();

    bool continuesNumber();

    void rejectBadNumber();

    void consumeFloatSuffix();

    void consumeIntSuffix();

    void identifier();

    void Char();

    void comment();

    void handleLineMarker(int hashCol);

    // ============================================================
    // Main dispatch — branches on the next char to pick a scanner
    // ============================================================

    void scanToken();

    // ============================================================
    // Driver and output
    // ============================================================

    std::vector<Token> generateTokens();
    void printTokens();
};

} // namespace cc::lexer
