#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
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

// Compact, copy-cheap representation of a token's Prosser hide-set (sorted,
// deduplicated macro names; nullptr represents the empty set).
using HideSet = std::shared_ptr<const std::vector<std::string>>;

// Interned logical filename shared across all tokens from the same source file.
using SharedFileName = std::shared_ptr<const std::string>;

struct PPToken
{
    PPTokenKind kind = PPTokenKind::Eof;
    std::string text;
    SharedFileName file;
    int64_t line = 1;
    int col = 1;
    bool leadingSpace = false; // preceded by horizontal whitespace or a comment
    bool atBOL = false;        // first non-whitespace token on a logical line
    bool isPasteOp = false;    // true only for '##' operators written in a macro body
    HideSet hideSet;

    bool is(PPTokenKind k) const { return kind == k; }
    bool isPunct(const char *s) const { return kind == PPTokenKind::Punct && text == s; }
    bool isIdent(const char *s) const { return kind == PPTokenKind::Ident && text == s; }
    const std::string &fileName() const
    {
        static const std::string kEmpty;
        return file ? *file : kEmpty;
    }
};

struct MacroDef
{
    std::string name;
    bool isFunctionLike = false;
    bool isVariadic = false;
    bool isBuiltin = false;
    std::vector<std::string> params;          // fixed parameter names only
    std::optional<std::string> variadicParam; // "__VA_ARGS__" or GNU named variadic
    std::vector<PPToken> body;
};

} // namespace cc::pp
