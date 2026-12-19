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

constexpr int kMaxExprDepth = 200;

struct PPVal
{
    uint64_t bits = 0;
    bool isUnsigned = false;

    int64_t asSigned() const { return static_cast<int64_t>(bits); }
    bool truthy() const { return bits != 0; }
};

bool parseCharLiteral(const std::string &lit, PPVal &out, bool plainCharUnsigned)
{
    // Strip optional character literal encoding prefix (L, u, U, u8).
    size_t quotePos = 0;
    bool isWideOrUtf = false;
    bool isUnsignedCharLit = false;
    if (lit.size() >= 2 && lit[0] == 'u' && lit[1] == '8')
    {
        quotePos = 2;
        isWideOrUtf = true;
        isUnsignedCharLit = true;
    }
    else if (!lit.empty() && (lit[0] == 'L' || lit[0] == 'u' || lit[0] == 'U'))
    {
        quotePos = 1;
        isWideOrUtf = true;
        isUnsignedCharLit = (lit[0] == 'u' || lit[0] == 'U');
    }

    if (lit.size() < quotePos + 3 || lit[quotePos] != '\'' || lit.back() != '\'')
        return false;

    size_t i = quotePos + 1;
    const size_t end = lit.size() - 1;
    uint64_t val = 0;
    int charCount = 0;
    while (i < end)
    {
        uint64_t ch = 0;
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
                uint64_t v = 0;
                while (i < end && std::isxdigit(static_cast<unsigned char>(lit[i])))
                {
                    char d = lit[i++];
                    v = v * 16 +
                        static_cast<uint64_t>(
                            std::isdigit(static_cast<unsigned char>(d))
                                ? (d - '0')
                                : (std::tolower(static_cast<unsigned char>(d)) - 'a' + 10));
                }
                ch = isWideOrUtf ? (v & 0xFFFFFFFFULL) : (v & 0xFFULL);
                break;
            }
            default:
                if (lit[i] >= '0' && lit[i] <= '7')
                {
                    uint64_t v = 0;
                    for (int k = 0; k < 3 && i < end && lit[i] >= '0' && lit[i] <= '7'; ++k)
                        v = v * 8 + static_cast<uint64_t>(lit[i++] - '0');
                    ch = isWideOrUtf ? (v & 0xFFFFFFFFULL) : (v & 0xFFULL);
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
        if (isWideOrUtf)
            val = ch;
        else
            val = (val << 8) | (ch & 0xFFULL);
        ++charCount;
    }

    if (!isWideOrUtf && charCount == 1)
    {
        if (plainCharUnsigned)
            out = PPVal{val & 0xFFULL, false};
        else
            out = PPVal{static_cast<uint64_t>(
                            static_cast<int64_t>(static_cast<signed char>(val & 0xFFULL))),
                        false};
    }
    else
    {
        out = PPVal{val, isUnsignedCharLit};
    }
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

    // Validate standard C integer suffixes: optional u/U and optional l/L/ll/LL
    // in either order, rejecting duplicates like `1uu`, `1lul`, `1lll`, `1lL`.
    const std::string suffix = text.substr(i);
    bool isUnsigned = false;
    if (!suffix.empty())
    {
        size_t s = 0;
        bool seenU = false;
        bool seenL = false;
        while (s < suffix.size())
        {
            const char c = suffix[s];
            if (c == 'u' || c == 'U')
            {
                if (seenU)
                    return false;
                seenU = true;
                isUnsigned = true;
                ++s;
            }
            else if (c == 'l' || c == 'L')
            {
                if (seenL)
                    return false;
                seenL = true;
                ++s;
                if (s < suffix.size() && suffix[s] == c)
                    ++s; // ll or LL
            }
            else
            {
                return false;
            }
        }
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
    int64_t line_;
    int col_;
    std::string file_;
    bool plainCharUnsigned_;
    int depth_ = 0;
    bool hadError_ = false;

    struct DepthGuard
    {
        int &d;
        explicit DepthGuard(int &depth) : d(depth) { ++d; }
        ~DepthGuard() { --d; }
    };

    void err(const std::string &msg)
    {
        if (!hadError_)
        {
            hadError_ = true;
            const int64_t rawLine = pos_ < tokens_.size() ? tokens_[pos_].line : line_;
            const int l = rawLine > std::numeric_limits<int>::max()
                              ? std::numeric_limits<int>::max()
                              : (rawLine < 1 ? 1 : static_cast<int>(rawLine));
            const int c = pos_ < tokens_.size() ? tokens_[pos_].col : col_;
            const std::string &f = (pos_ < tokens_.size() && !tokens_[pos_].fileName().empty())
                                       ? tokens_[pos_].fileName()
                                       : file_;
            diag_.report(diag::DiagLevel::PREPROCESSOR, {l, c, f}, msg);
        }
    }

    bool checkDepth()
    {
        if (depth_ > kMaxExprDepth)
        {
            err("#if expression nesting too deep");
            return false;
        }
        return !hadError_;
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
        while (!hadError_ && matchPunct(","))
            v = parseTernary(eval);
        return v;
    }

    PPVal parseTernary(bool eval)
    {
        PPVal cond = parseLogOr(eval);
        if (!hadError_ && matchPunct("?"))
        {
            DepthGuard guard(depth_);
            if (!checkDepth())
                return {};
            PPVal t = parseComma(eval && cond.truthy());
            if (!hadError_ && !matchPunct(":"))
                err("expected ':' in #if ternary expression");
            if (hadError_)
                return {};
            PPVal f = parseTernary(eval && !cond.truthy());
            const bool uns = t.isUnsigned || f.isUnsigned;
            return cond.truthy() ? PPVal{t.bits, uns} : PPVal{f.bits, uns};
        }
        return cond;
    }

    PPVal parseLogOr(bool eval)
    {
        PPVal v = parseLogAnd(eval);
        while (!hadError_ && matchPunct("||"))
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
        while (!hadError_ && matchPunct("&&"))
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
        while (!hadError_ && matchPunct("|"))
        {
            PPVal r = parseBitXor(eval);
            v = PPVal{v.bits | r.bits, v.isUnsigned || r.isUnsigned};
        }
        return v;
    }

    PPVal parseBitXor(bool eval)
    {
        PPVal v = parseBitAnd(eval);
        while (!hadError_ && matchPunct("^"))
        {
            PPVal r = parseBitAnd(eval);
            v = PPVal{v.bits ^ r.bits, v.isUnsigned || r.isUnsigned};
        }
        return v;
    }

    PPVal parseBitAnd(bool eval)
    {
        PPVal v = parseEquality(eval);
        while (!hadError_ && matchPunct("&"))
        {
            PPVal r = parseEquality(eval);
            v = PPVal{v.bits & r.bits, v.isUnsigned || r.isUnsigned};
        }
        return v;
    }

    PPVal parseEquality(bool eval)
    {
        PPVal v = parseRelational(eval);
        while (!hadError_ && !atEnd())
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
        while (!hadError_ && !atEnd())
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
        while (!hadError_ && !atEnd())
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
        while (!hadError_ && !atEnd())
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
        while (!hadError_ && !atEnd())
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
        if (hadError_)
            return {};
        if (matchPunct("+"))
        {
            DepthGuard guard(depth_);
            if (!checkDepth())
                return {};
            return parseUnary(eval);
        }
        if (matchPunct("-"))
        {
            DepthGuard guard(depth_);
            if (!checkDepth())
                return {};
            PPVal v = parseUnary(eval);
            return PPVal{0ULL - v.bits, v.isUnsigned};
        }
        if (matchPunct("~"))
        {
            DepthGuard guard(depth_);
            if (!checkDepth())
                return {};
            PPVal v = parseUnary(eval);
            return PPVal{~v.bits, v.isUnsigned};
        }
        if (matchPunct("!"))
        {
            DepthGuard guard(depth_);
            if (!checkDepth())
                return {};
            PPVal v = parseUnary(eval);
            return PPVal{v.truthy() ? 0ULL : 1ULL, false};
        }
        return parsePrimary(eval);
    }

    PPVal parsePrimary(bool eval)
    {
        if (hadError_)
            return {};
        if (atEnd())
        {
            err("unexpected end of #if expression");
            return {};
        }
        if (matchPunct("("))
        {
            DepthGuard guard(depth_);
            if (!checkDepth())
                return {};
            PPVal v = parseComma(eval);
            if (!hadError_ && !matchPunct(")"))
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
            PPVal cv;
            if (!parseCharLiteral(t.text, cv, plainCharUnsigned_))
            {
                err("invalid character constant '" + t.text + "' in #if expression");
                return {};
            }
            return cv;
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
    IfExprParser(const std::vector<PPToken> &tokens, diag::DiagnosticEngine &diag, int64_t line,
                 int col, std::string file, bool plainCharUnsigned)
        : tokens_(tokens), diag_(diag), line_(line), col_(col), file_(std::move(file)),
          plainCharUnsigned_(plainCharUnsigned)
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
    auto expanded = expandTokens(exprTokens, /*allowMultilineArgs=*/false, /*inIfExpr=*/true);
    std::vector<PPToken> out;
    out.reserve(expanded.size());
    for (auto &t : expanded)
    {
        if (t.kind != PPTokenKind::Newline && t.kind != PPTokenKind::Eof)
            out.push_back(std::move(t));
    }
    return out;
}

bool Preprocessor::evalIfCondition(const std::vector<PPToken> &exprTokens, int64_t line, int col,
                                   const std::string &file)
{
    auto ready = prepareIfExprTokens(exprTokens);
    if (fatalAborted_ || (diag_.hasErrors() && ready.empty()))
        return false;
    IfExprParser parser(ready, diag_, line, col, file, isPlainCharUnsigned());
    return parser.evaluate();
}

} // namespace cc::pp
