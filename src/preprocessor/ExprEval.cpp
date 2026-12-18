#include "preprocessor/Preprocessor.h"

#include <cctype>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace cc::pp
{
namespace
{

struct PPVal
{
    uint64_t bits = 0;
    bool isUnsigned = false;

    int64_t asSigned() const { return static_cast<int64_t>(bits); }
    bool truthy() const { return bits != 0; }
};

bool parseCharLiteral(const std::string &lit, int64_t &out)
{
    if (lit.size() < 3 || lit.front() != '\'' || lit.back() != '\'')
        return false;
    size_t i = 1;
    const size_t end = lit.size() - 1;
    uint64_t val = 0;
    while (i < end)
    {
        unsigned char ch = 0;
        if (lit[i] == '\\' && i + 1 < end)
        {
            ++i;
            switch (lit[i])
            {
            case 'n':
                ch = '\n';
                ++i;
                break;
            case 't':
                ch = '\t';
                ++i;
                break;
            case 'r':
                ch = '\r';
                ++i;
                break;
            case 'a':
                ch = '\a';
                ++i;
                break;
            case 'b':
                ch = '\b';
                ++i;
                break;
            case 'f':
                ch = '\f';
                ++i;
                break;
            case 'v':
                ch = '\v';
                ++i;
                break;
            case '\\':
                ch = '\\';
                ++i;
                break;
            case '\'':
                ch = '\'';
                ++i;
                break;
            case '"':
                ch = '"';
                ++i;
                break;
            case '?':
                ch = '?';
                ++i;
                break;
            case 'x':
            {
                ++i;
                unsigned int v = 0;
                while (i < end && std::isxdigit(static_cast<unsigned char>(lit[i])))
                {
                    char d = lit[i++];
                    v = v * 16 +
                        static_cast<unsigned int>(
                            std::isdigit(static_cast<unsigned char>(d))
                                ? (d - '0')
                                : (std::tolower(static_cast<unsigned char>(d)) - 'a' + 10));
                }
                ch = static_cast<unsigned char>(v & 0xFFu);
                break;
            }
            default:
                if (lit[i] >= '0' && lit[i] <= '7')
                {
                    unsigned int v = 0;
                    for (int k = 0; k < 3 && i < end && lit[i] >= '0' && lit[i] <= '7'; ++k)
                        v = v * 8 + static_cast<unsigned int>(lit[i++] - '0');
                    ch = static_cast<unsigned char>(v & 0xFFu);
                }
                else
                {
                    ch = static_cast<unsigned char>(lit[i++]);
                }
                break;
            }
        }
        else
        {
            ch = static_cast<unsigned char>(lit[i++]);
        }
        val = (val << 8) | ch;
    }
    // Single-char literal sign-extends like signed char (matching x86-64 C char).
    if (val <= 0xFFu)
        out = static_cast<int64_t>(static_cast<signed char>(val));
    else
        out = static_cast<int64_t>(val);
    return true;
}

bool parseIntLiteral(const std::string &text, PPVal &out)
{
    if (text.empty())
        return false;
    size_t i = 0;
    int base = 10;
    if (text[0] == '0' && text.size() > 1)
    {
        if (text[1] == 'x' || text[1] == 'X')
        {
            base = 16;
            i = 2;
        }
        else if (text[1] == 'b' || text[1] == 'B')
        {
            base = 2;
            i = 2;
        }
        else if (std::isdigit(static_cast<unsigned char>(text[1])))
        {
            base = 8;
            i = 1;
        }
    }

    uint64_t val = 0;
    bool anyDigit = (i == 0 && text[0] == '0');
    while (i < text.size())
    {
        const char c = text[i];
        int d = -1;
        if (c >= '0' && c <= '9')
            d = c - '0';
        else if (c >= 'a' && c <= 'f')
            d = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            d = c - 'A' + 10;
        else
            break;
        if (d >= base)
            break;
        anyDigit = true;
        val = val * static_cast<uint64_t>(base) + static_cast<uint64_t>(d);
        ++i;
    }
    if (!anyDigit)
        return false;

    bool isUnsigned = false;
    while (i < text.size())
    {
        const char c = text[i++];
        if (c == 'u' || c == 'U')
            isUnsigned = true;
        else if (c == 'l' || c == 'L')
            continue;
        else
            return false;
    }

    // Values >= 2^63 don't fit in int64_t, so promote to unsigned.
    if (val > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()))
        isUnsigned = true;
    out = PPVal{val, isUnsigned};
    return true;
}

class IfExprParser
{
    const std::vector<PPToken> &tokens_;
    size_t pos_ = 0;
    diag::DiagnosticEngine &diag_;
    int line_;
    int col_;
    bool hadError_ = false;

    void err(const std::string &msg)
    {
        if (!hadError_)
        {
            hadError_ = true;
            const int l = pos_ < tokens_.size() ? tokens_[pos_].line : line_;
            const int c = pos_ < tokens_.size() ? tokens_[pos_].col : col_;
            diag_.report(diag::DiagLevel::PREPROCESSOR, {l, c}, msg);
        }
    }

    bool atEnd() const { return pos_ >= tokens_.size(); }
    const PPToken &cur() const { return tokens_[pos_]; }

    bool matchPunct(const char *p)
    {
        if (!atEnd() && cur().isPunct(p))
        {
            ++pos_;
            return true;
        }
        return false;
    }

    PPVal parseComma(bool eval)
    {
        PPVal v = parseTernary(eval);
        while (matchPunct(","))
            v = parseTernary(eval);
        return v;
    }

    PPVal parseTernary(bool eval)
    {
        PPVal cond = parseLogOr(eval);
        if (matchPunct("?"))
        {
            PPVal t = parseComma(eval && cond.truthy());
            if (!matchPunct(":"))
                err("expected ':' in #if ternary expression");
            PPVal f = parseTernary(eval && !cond.truthy());
            const bool uns = t.isUnsigned || f.isUnsigned;
            return cond.truthy() ? PPVal{t.bits, uns} : PPVal{f.bits, uns};
        }
        return cond;
    }

    PPVal parseLogOr(bool eval)
    {
        PPVal v = parseLogAnd(eval);
        while (matchPunct("||"))
        {
            const bool lhsTrue = eval && v.truthy();
            PPVal rhs = parseLogAnd(eval && !lhsTrue);
            v = PPVal{(v.truthy() || rhs.truthy()) ? 1ULL : 0ULL, false};
        }
        return v;
    }

    PPVal parseLogAnd(bool eval)
    {
        PPVal v = parseBitOr(eval);
        while (matchPunct("&&"))
        {
            const bool lhsTrue = eval && v.truthy();
            PPVal rhs = parseBitOr(eval && lhsTrue);
            v = PPVal{(v.truthy() && rhs.truthy()) ? 1ULL : 0ULL, false};
        }
        return v;
    }

    PPVal parseBitOr(bool eval)
    {
        PPVal v = parseBitXor(eval);
        while (matchPunct("|"))
        {
            PPVal r = parseBitXor(eval);
            v = PPVal{v.bits | r.bits, v.isUnsigned || r.isUnsigned};
        }
        return v;
    }

    PPVal parseBitXor(bool eval)
    {
        PPVal v = parseBitAnd(eval);
        while (matchPunct("^"))
        {
            PPVal r = parseBitAnd(eval);
            v = PPVal{v.bits ^ r.bits, v.isUnsigned || r.isUnsigned};
        }
        return v;
    }

    PPVal parseBitAnd(bool eval)
    {
        PPVal v = parseEquality(eval);
        while (matchPunct("&"))
        {
            PPVal r = parseEquality(eval);
            v = PPVal{v.bits & r.bits, v.isUnsigned || r.isUnsigned};
        }
        return v;
    }

    PPVal parseEquality(bool eval)
    {
        PPVal v = parseRelational(eval);
        while (!atEnd())
        {
            if (matchPunct("=="))
            {
                PPVal r = parseRelational(eval);
                v = PPVal{(v.bits == r.bits) ? 1ULL : 0ULL, false};
            }
            else if (matchPunct("!="))
            {
                PPVal r = parseRelational(eval);
                v = PPVal{(v.bits != r.bits) ? 1ULL : 0ULL, false};
            }
            else
            {
                break;
            }
        }
        return v;
    }

    PPVal parseRelational(bool eval)
    {
        PPVal v = parseShift(eval);
        while (!atEnd())
        {
            const bool isLt = matchPunct("<");
            const bool isLe = !isLt && matchPunct("<=");
            const bool isGt = !isLt && !isLe && matchPunct(">");
            const bool isGe = !isLt && !isLe && !isGt && matchPunct(">=");
            if (!isLt && !isLe && !isGt && !isGe)
                break;
            PPVal r = parseShift(eval);
            const bool uns = v.isUnsigned || r.isUnsigned;
            bool res = false;
            if (isLt)
                res = uns ? (v.bits < r.bits) : (v.asSigned() < r.asSigned());
            else if (isLe)
                res = uns ? (v.bits <= r.bits) : (v.asSigned() <= r.asSigned());
            else if (isGt)
                res = uns ? (v.bits > r.bits) : (v.asSigned() > r.asSigned());
            else
                res = uns ? (v.bits >= r.bits) : (v.asSigned() >= r.asSigned());
            v = PPVal{res ? 1ULL : 0ULL, false};
        }
        return v;
    }

    PPVal parseShift(bool eval)
    {
        PPVal v = parseAdditive(eval);
        while (!atEnd())
        {
            if (matchPunct("<<"))
            {
                PPVal r = parseAdditive(eval);
                if (eval)
                {
                    const uint64_t sh = r.bits;
                    v.bits = (sh >= 64) ? 0ULL : (v.bits << sh);
                }
            }
            else if (matchPunct(">>"))
            {
                PPVal r = parseAdditive(eval);
                if (eval)
                {
                    const uint64_t sh = r.bits;
                    if (v.isUnsigned)
                        v.bits = (sh >= 64) ? 0ULL : (v.bits >> sh);
                    else if (sh >= 64)
                        v.bits = (v.asSigned() < 0) ? ~0ULL : 0ULL;
                    else
                        v.bits = static_cast<uint64_t>(v.asSigned() >> sh);
                }
            }
            else
            {
                break;
            }
        }
        return v;
    }

    PPVal parseAdditive(bool eval)
    {
        PPVal v = parseMultiplicative(eval);
        while (!atEnd())
        {
            if (matchPunct("+"))
            {
                PPVal r = parseMultiplicative(eval);
                v = PPVal{v.bits + r.bits, v.isUnsigned || r.isUnsigned};
            }
            else if (matchPunct("-"))
            {
                PPVal r = parseMultiplicative(eval);
                v = PPVal{v.bits - r.bits, v.isUnsigned || r.isUnsigned};
            }
            else
            {
                break;
            }
        }
        return v;
    }

    PPVal parseMultiplicative(bool eval)
    {
        PPVal v = parseUnary(eval);
        while (!atEnd())
        {
            if (matchPunct("*"))
            {
                PPVal r = parseUnary(eval);
                v = PPVal{v.bits * r.bits, v.isUnsigned || r.isUnsigned};
            }
            else if (matchPunct("/"))
            {
                PPVal r = parseUnary(eval);
                const bool uns = v.isUnsigned || r.isUnsigned;
                if (!eval)
                {
                    v = PPVal{0, uns};
                }
                else if (r.bits == 0)
                {
                    err("division by zero in #if expression");
                    v = PPVal{0, uns};
                }
                else if (uns)
                {
                    v = PPVal{v.bits / r.bits, true};
                }
                else if (v.asSigned() == std::numeric_limits<int64_t>::min() && r.asSigned() == -1)
                {
                    v = PPVal{static_cast<uint64_t>(std::numeric_limits<int64_t>::min()), false};
                }
                else
                {
                    v = PPVal{static_cast<uint64_t>(v.asSigned() / r.asSigned()), false};
                }
            }
            else if (matchPunct("%"))
            {
                PPVal r = parseUnary(eval);
                const bool uns = v.isUnsigned || r.isUnsigned;
                if (!eval)
                {
                    v = PPVal{0, uns};
                }
                else if (r.bits == 0)
                {
                    err("remainder by zero in #if expression");
                    v = PPVal{0, uns};
                }
                else if (uns)
                {
                    v = PPVal{v.bits % r.bits, true};
                }
                else if (v.asSigned() == std::numeric_limits<int64_t>::min() && r.asSigned() == -1)
                {
                    v = PPVal{0, false};
                }
                else
                {
                    v = PPVal{static_cast<uint64_t>(v.asSigned() % r.asSigned()), false};
                }
            }
            else
            {
                break;
            }
        }
        return v;
    }

    PPVal parseUnary(bool eval)
    {
        if (matchPunct("+"))
            return parseUnary(eval);
        if (matchPunct("-"))
        {
            PPVal v = parseUnary(eval);
            return PPVal{0ULL - v.bits, v.isUnsigned};
        }
        if (matchPunct("~"))
        {
            PPVal v = parseUnary(eval);
            return PPVal{~v.bits, v.isUnsigned};
        }
        if (matchPunct("!"))
        {
            PPVal v = parseUnary(eval);
            return PPVal{v.truthy() ? 0ULL : 1ULL, false};
        }
        return parsePrimary(eval);
    }

    PPVal parsePrimary(bool eval)
    {
        if (atEnd())
        {
            err("unexpected end of #if expression");
            return {};
        }
        if (matchPunct("("))
        {
            PPVal v = parseComma(eval);
            if (!matchPunct(")"))
                err("expected ')' in #if expression");
            return v;
        }
        const PPToken &t = cur();
        if (t.kind == PPTokenKind::Number)
        {
            ++pos_;
            PPVal v;
            if (!parseIntLiteral(t.text, v))
            {
                err("invalid integer constant '" + t.text + "' in #if expression");
                return {};
            }
            return v;
        }
        if (t.kind == PPTokenKind::CharLit)
        {
            ++pos_;
            int64_t cv = 0;
            if (!parseCharLiteral(t.text, cv))
            {
                err("invalid character constant '" + t.text + "' in #if expression");
                return {};
            }
            return PPVal{static_cast<uint64_t>(cv), false};
        }
        if (t.kind == PPTokenKind::Ident)
        {
            // Per ISO C 6.10.1: any remaining identifier in #if evaluates to 0.
            ++pos_;
            return PPVal{0, false};
        }
        err("unexpected token '" + t.text + "' in #if expression");
        ++pos_;
        return {};
    }

  public:
    IfExprParser(const std::vector<PPToken> &tokens, diag::DiagnosticEngine &diag, int line,
                 int col)
        : tokens_(tokens), diag_(diag), line_(line), col_(col)
    {
    }

    bool evaluate()
    {
        if (tokens_.empty())
        {
            err("expected expression after #if/#elif");
            return false;
        }
        PPVal result = parseComma(/*eval=*/true);
        if (!atEnd() && !hadError_)
            err("unexpected trailing token '" + cur().text + "' in #if expression");
        return result.truthy();
    }
};

} // namespace

std::vector<PPToken> Preprocessor::prepareIfExprTokens(const std::vector<PPToken> &exprTokens)
{
    // Pass 1: resolve `defined X` and `defined(X)` BEFORE macro expansion so the
    // queried macro name is never expanded.
    std::vector<PPToken> pre;
    pre.reserve(exprTokens.size());
    for (size_t i = 0; i < exprTokens.size(); ++i)
    {
        if (exprTokens[i].isIdent("defined"))
        {
            const PPToken &loc = exprTokens[i];
            bool hasParen = false;
            size_t j = i + 1;
            if (j < exprTokens.size() && exprTokens[j].isPunct("("))
            {
                hasParen = true;
                ++j;
            }
            if (j >= exprTokens.size() || exprTokens[j].kind != PPTokenKind::Ident)
            {
                error(loc.line, loc.col, "expected macro name after 'defined'");
                return {};
            }
            const bool isDef = macros_.find(exprTokens[j].text) != macros_.end();
            ++j;
            if (hasParen)
            {
                if (j >= exprTokens.size() || !exprTokens[j].isPunct(")"))
                {
                    error(loc.line, loc.col, "expected ')' after 'defined(...'");
                    return {};
                }
                ++j;
            }
            PPToken num;
            num.kind = PPTokenKind::Number;
            num.text = isDef ? "1" : "0";
            num.file = loc.file;
            num.line = loc.line;
            num.col = loc.col;
            pre.push_back(std::move(num));
            i = j - 1;
            continue;
        }
        pre.push_back(exprTokens[i]);
    }

    // Pass 2: macro-expand the expression tokens.
    auto expanded = expandTokens(pre, /*allowMultilineArgs=*/false);

    // Pass 3: also support `defined` generated via macro expansion (common C idiom
    // accepted by GCC/Clang, e.g. `#define IS_DEF(x) defined(x)`).
    std::vector<PPToken> post;
    post.reserve(expanded.size());
    for (size_t i = 0; i < expanded.size(); ++i)
    {
        if (expanded[i].isIdent("defined"))
        {
            const PPToken &loc = expanded[i];
            bool hasParen = false;
            size_t j = i + 1;
            if (j < expanded.size() && expanded[j].isPunct("("))
            {
                hasParen = true;
                ++j;
            }
            if (j < expanded.size() && expanded[j].kind == PPTokenKind::Ident)
            {
                const bool isDef = macros_.find(expanded[j].text) != macros_.end();
                ++j;
                if (hasParen && j < expanded.size() && expanded[j].isPunct(")"))
                    ++j;
                PPToken num;
                num.kind = PPTokenKind::Number;
                num.text = isDef ? "1" : "0";
                num.file = loc.file;
                num.line = loc.line;
                num.col = loc.col;
                post.push_back(std::move(num));
                i = j - 1;
                continue;
            }
        }
        if (expanded[i].kind != PPTokenKind::Newline && expanded[i].kind != PPTokenKind::Eof)
            post.push_back(std::move(expanded[i]));
    }
    return post;
}

bool Preprocessor::evalIfCondition(const std::vector<PPToken> &exprTokens, int line, int col)
{
    auto ready = prepareIfExprTokens(exprTokens);
    if (diag_.hasErrors() && ready.empty())
        return false;
    IfExprParser parser(ready, diag_, line, col);
    return parser.evaluate();
}

} // namespace cc::pp
