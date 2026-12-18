#pragma once

#include <string>
#include <unordered_set>
#include <vector>

namespace cc::pp
{

enum class PPTokenKind
{
    Ident,
    Number,
    StringLit,
    CharLit,
    Punct,
    Newline,
    Placemarker, // internal empty-argument marker for ## token pasting
    Other,
    Eof
};

struct PPToken
{
    PPTokenKind kind = PPTokenKind::Eof;
    std::string text;
    std::string file;
    int line = 1;
    int col = 1;
    bool leadingSpace = false; // preceded by horizontal whitespace or a comment
    bool atBOL = false;        // first non-whitespace token on a logical line
    std::unordered_set<std::string> hideSet;

    bool is(PPTokenKind k) const { return kind == k; }
    bool isPunct(const char *s) const { return kind == PPTokenKind::Punct && text == s; }
    bool isIdent(const char *s) const { return kind == PPTokenKind::Ident && text == s; }
};

struct MacroDef
{
    std::string name;
    bool isFunctionLike = false;
    bool isVariadic = false;
    bool isBuiltin = false;
    std::vector<std::string> params;
    std::vector<PPToken> body;
};

} // namespace cc::pp
