#include "preprocessor/Preprocessor.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <sstream>

namespace cc::pp
{
namespace
{

constexpr int kMaxIncludeDepth = 64;

bool isIdentStart(char c) { return std::isalpha(static_cast<unsigned char>(c)) || c == '_'; }

bool isIdentContinue(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_'; }

bool isDigit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }

bool isValidIdent(const std::string &s)
{
    if (s.empty() || !isIdentStart(s[0]))
        return false;
    for (size_t i = 1; i < s.size(); ++i)
        if (!isIdentContinue(s[i]))
            return false;
    return true;
}

std::string escapeLineMarkerFile(const std::string &raw)
{
    std::string out;
    out.reserve(raw.size() + 4);
    for (unsigned char uc : raw)
    {
        switch (uc)
        {
        case '\\':
            out += "\\\\";
            break;
        case '"':
            out += "\\\"";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            out.push_back(static_cast<char>(uc));
            break;
        }
    }
    return out;
}

std::string unescapeCString(const std::string &inner)
{
    std::string out;
    out.reserve(inner.size());
    for (size_t i = 0; i < inner.size(); ++i)
    {
        if (inner[i] == '\\' && i + 1 < inner.size())
        {
            ++i;
            switch (inner[i])
            {
            case '\\':
                out.push_back('\\');
                break;
            case '"':
                out.push_back('"');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'r':
                out.push_back('\r');
                break;
            default:
                out.push_back(inner[i]);
                break;
            }
        }
        else
        {
            out.push_back(inner[i]);
        }
    }
    return out;
}

void formatDateAndTime(std::string &dateLit, std::string &timeLit)
{
    static const char *const kMonths[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                            "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    std::time_t now = std::time(nullptr);
    bool useUtc = false;
    if (const char *sde = std::getenv("SOURCE_DATE_EPOCH"); sde != nullptr && *sde != '\0')
    {
        int64_t epoch = 0;
        const std::string sdeStr(sde);
        const auto [ptr, ec] = std::from_chars(sdeStr.data(), sdeStr.data() + sdeStr.size(), epoch);
        if (ec == std::errc{} && ptr == sdeStr.data() + sdeStr.size() && epoch >= 0)
        {
            now = static_cast<std::time_t>(epoch);
            useUtc = true;
        }
    }

    std::tm tmBuf{};
    bool ok = false;
#ifdef _WIN32
    ok = useUtc ? (gmtime_s(&tmBuf, &now) == 0) : (localtime_s(&tmBuf, &now) == 0);
#else
    ok = useUtc ? (gmtime_r(&now, &tmBuf) != nullptr) : (localtime_r(&now, &tmBuf) != nullptr);
#endif
    if (!ok)
    {
        dateLit = "\"Jan  1 1970\"";
        timeLit = "\"00:00:00\"";
        return;
    }

    const int mon = (tmBuf.tm_mon >= 0 && tmBuf.tm_mon < 12) ? tmBuf.tm_mon : 0;
    char dBuf[32];
    char tBuf[32];
    std::snprintf(dBuf, sizeof(dBuf), "\"%s %2d %04d\"", kMonths[mon], tmBuf.tm_mday,
                  tmBuf.tm_year + 1900);
    std::snprintf(tBuf, sizeof(tBuf), "\"%02d:%02d:%02d\"", tmBuf.tm_hour, tmBuf.tm_min,
                  tmBuf.tm_sec);
    dateLit = dBuf;
    timeLit = tBuf;
}

struct IncludeDepthGuard
{
    int &depth;
    explicit IncludeDepthGuard(int &d) : depth(d) { ++depth; }
    ~IncludeDepthGuard() { --depth; }
};

std::string dirOfPath(const std::string &path)
{
    const auto pos = path.find_last_of("/\\");
    if (pos == std::string::npos)
        return ".";
    if (pos == 0)
        return path.substr(0, 1);
    return path.substr(0, pos);
}

std::string canonicalFileKey(const std::string &path)
{
    if (path.empty())
        return path;
    std::error_code ec;
    const auto canon = std::filesystem::weakly_canonical(std::filesystem::path(path), ec);
    if (!ec)
        return canon.string();
    return std::filesystem::path(path).lexically_normal().string();
}

bool isRegularFileNoThrow(const std::filesystem::path &p)
{
    std::error_code ec;
    const auto st = std::filesystem::status(p, ec);
    return !ec && std::filesystem::is_regular_file(st);
}

std::string normalizeLineEndings(const std::string &src)
{
    std::string out;
    out.reserve(src.size());
    for (size_t i = 0; i < src.size(); ++i)
    {
        if (src[i] == '\r')
        {
            if (i + 1 < src.size() && src[i + 1] == '\n')
                ++i;
            out.push_back('\n');
        }
        else
        {
            out.push_back(src[i]);
        }
    }
    return out;
}

// True if emitting `b` immediately after `a` with no space could change how
// the C lexer tokenizes them (e.g. `int` + `x` -> `intx`, `+` + `+` -> `++`,
// `/` + `*` -> comment start, `.` + `0` -> float).
bool needsSeparator(const PPToken &a, const PPToken &b)
{
    if (a.text.empty() || b.text.empty())
        return false;
    const char last = a.text.back();
    const char first = b.text.front();

    if ((isIdentContinue(last) || last == '.') && (isIdentContinue(first) || first == '.'))
        return true;
    if (a.kind == PPTokenKind::Number && (first == '+' || first == '-'))
        return true;
    // Prevent an identifier like `L`, `u`, `U`, `u8` from fusing with a
    // following string or character literal (`P"x"` -> `L "x"`, not `L"x"`).
    if (a.kind == PPTokenKind::Ident &&
        (b.kind == PPTokenKind::StringLit || b.kind == PPTokenKind::CharLit))
        return true;

    // Prevent two punctuators from accidentally fusing into a longer punctuator
    // or comment delimiter (`//`, `/*`).
    if (a.kind == PPTokenKind::Punct && b.kind == PPTokenKind::Punct)
    {
        if (last == '/' && (first == '/' || first == '*' || first == '='))
            return true;
        if (last == '+' && (first == '+' || first == '='))
            return true;
        if (last == '-' && (first == '-' || first == '=' || first == '>'))
            return true;
        if (last == '<' && (first == '<' || first == '='))
            return true;
        if (last == '>' && (first == '>' || first == '='))
            return true;
        if (last == '&' && (first == '&' || first == '='))
            return true;
        if (last == '|' && (first == '|' || first == '='))
            return true;
        if (last == '=' && first == '=')
            return true;
        if (last == '!' && first == '=')
            return true;
        if (last == '*' && first == '=')
            return true;
        if (last == '%' && first == '=')
            return true;
        if (last == '^' && first == '=')
            return true;
        if (last == '#' && first == '#')
            return true;
        if (last == '.' && first == '.')
            return true;
    }
    return false;
}

std::string readFileContents(const std::string &path, bool &ok)
{
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open())
    {
        ok = false;
        return {};
    }
    std::ostringstream buf;
    buf << in.rdbuf();
    ok = true;
    return buf.str();
}

// Scanner over a normalized source string implementing ISO C phase 2
// (backslash-newline splicing) while preserving exact physical line/col numbers.
class Phase2Scanner
{
    const std::string &src_;
    size_t pos_ = 0;
    int64_t line_ = 1;
    int col_ = 1;

    void skipLineSplices()
    {
        while (pos_ + 1 < src_.size() && src_[pos_] == '\\' && src_[pos_ + 1] == '\n')
        {
            pos_ += 2;
            ++line_;
            col_ = 1;
        }
    }

  public:
    Phase2Scanner(const std::string &src, int64_t startLine) : src_(src), line_(startLine)
    {
        skipLineSplices();
    }

    bool atEnd() const { return pos_ >= src_.size(); }
    int64_t line() const { return line_; }
    int col() const { return col_; }

    char peek() const { return pos_ < src_.size() ? src_[pos_] : '\0'; }

    // Peek the next logical character after the current one (skipping any
    // intervening backslash-newline splices).
    char peekNext() const
    {
        size_t p = pos_;
        if (p >= src_.size())
            return '\0';
        ++p;
        while (p + 1 < src_.size() && src_[p] == '\\' && src_[p + 1] == '\n')
            p += 2;
        return p < src_.size() ? src_[p] : '\0';
    }

    char peekAt(int offset) const
    {
        size_t p = pos_;
        for (int step = 0; step < offset; ++step)
        {
            if (p >= src_.size())
                return '\0';
            ++p;
            while (p + 1 < src_.size() && src_[p] == '\\' && src_[p + 1] == '\n')
                p += 2;
        }
        return p < src_.size() ? src_[p] : '\0';
    }

    char advance()
    {
        if (pos_ >= src_.size())
            return '\0';
        const char c = src_[pos_++];
        if (c == '\n')
        {
            ++line_;
            col_ = 1;
        }
        else
        {
            ++col_;
        }
        skipLineSplices();
        return c;
    }
};

} // namespace

Preprocessor::Preprocessor(diag::DiagnosticEngine &diag, PPOptions opts)
    : diag_(diag), opts_(std::move(opts))
{
    initPredefinedMacros();
}

void Preprocessor::error(int64_t line, int col, const std::string &msg, const std::string &file)
{
    const int clampedLine = line > std::numeric_limits<int>::max()
                                ? std::numeric_limits<int>::max()
                                : (line < 1 ? 1 : static_cast<int>(line));
    diag_.report(diag::DiagLevel::PREPROCESSOR, {clampedLine, col, file}, msg);
}

void Preprocessor::warn(int64_t line, int col, const std::string &msg, const std::string &file)
{
    const int clampedLine = line > std::numeric_limits<int>::max()
                                ? std::numeric_limits<int>::max()
                                : (line < 1 ? 1 : static_cast<int>(line));
    diag_.warn(diag::DiagLevel::PREPROCESSOR, {clampedLine, col, file}, msg);
}

SharedFileName Preprocessor::internFile(const std::string &name)
{
    auto it = fileInternPool_.find(name);
    if (it != fileInternPool_.end())
        return it->second;
    auto ptr = std::make_shared<const std::string>(name);
    fileInternPool_.emplace(name, ptr);
    return ptr;
}

bool Preprocessor::isPlainCharUnsigned() const
{
    return opts_.target == TargetTriple::AArch64Linux;
}

void Preprocessor::defineObjectMacro(const std::string &name, const std::string &value)
{
    MacroDef m;
    m.name = name;
    m.isFunctionLike = false;
    if (!value.empty())
    {
        auto toks = tokenize(value, "<built-in>", 1);
        for (auto &t : toks)
        {
            if (t.kind != PPTokenKind::Newline && t.kind != PPTokenKind::Eof)
                m.body.push_back(std::move(t));
        }
        if (!m.body.empty())
            m.body.front().leadingSpace = false;
    }
    macros_[name] = std::make_shared<const MacroDef>(std::move(m));
}

void Preprocessor::applyCliDefine(const std::string &name, const std::string &value)
{
    if (name.find('\n') != std::string::npos || name.find('\r') != std::string::npos ||
        value.find('\n') != std::string::npos || value.find('\r') != std::string::npos)
    {
        error(1, 1, "newline in -D macro definition '" + name + "'", "<command-line>");
        return;
    }

    const size_t parenPos = name.find('(');
    if (parenPos == std::string::npos)
    {
        if (!isValidIdent(name))
        {
            error(1, 1, "invalid macro name '" + name + "' in -D option", "<command-line>");
            return;
        }
    }
    else
    {
        const std::string base = name.substr(0, parenPos);
        if (!isValidIdent(base) || name.find(')', parenPos) != name.size() - 1)
        {
            error(1, 1, "invalid function-like macro '" + name + "' in -D option",
                  "<command-line>");
            return;
        }
    }

    const std::string synthetic = "#define " + name + (value.empty() ? "" : " " + value) + "\n";
    auto toks = tokenize(synthetic, "<command-line>", 1);
    std::vector<PPToken> dirLine;
    for (auto &t : toks)
    {
        if (t.kind == PPTokenKind::Newline || t.kind == PPTokenKind::Eof)
            break;
        dirLine.push_back(std::move(t));
    }
    handleDefine(dirLine);
}

void Preprocessor::applyCliUndef(const std::string &name)
{
    if (!isValidIdent(name) || name == "defined")
    {
        error(1, 1, "invalid macro name '" + name + "' in -U option", "<command-line>");
        return;
    }
    macros_.erase(name);
}

void Preprocessor::initPredefinedMacros()
{
    // Standard ISO C predefined macros.
    defineObjectMacro("__STDC__", "1");
    defineObjectMacro("__STDC_HOSTED__", "1");
    std::string dateLit;
    std::string timeLit;
    formatDateAndTime(dateLit, timeLit);
    defineObjectMacro("__DATE__", dateLit);
    defineObjectMacro("__TIME__", timeLit);
    defineObjectMacro("__CHAR_BIT__", "8");
    defineObjectMacro("__SIZEOF_INT__", "4");
    defineObjectMacro("__SIZEOF_LONG__", "8");
    defineObjectMacro("__SIZEOF_POINTER__", "8");

    switch (opts_.stdMode)
    {
    case CStandard::C89:
        break;
    case CStandard::C99:
        defineObjectMacro("__STDC_VERSION__", "199901L");
        break;
    case CStandard::C11:
        defineObjectMacro("__STDC_VERSION__", "201112L");
        break;
    case CStandard::C23:
        defineObjectMacro("__STDC_VERSION__", "202311L");
        break;
    }

    // Target architecture & OS macros derived from TargetTriple.
    switch (opts_.target)
    {
    case TargetTriple::X86_64Linux:
        defineObjectMacro("__x86_64__", "1");
        defineObjectMacro("__x86_64", "1");
        defineObjectMacro("__amd64__", "1");
        defineObjectMacro("__LP64__", "1");
        defineObjectMacro("_LP64", "1");
        defineObjectMacro("__linux__", "1");
        defineObjectMacro("__unix__", "1");
        defineObjectMacro("__ELF__", "1");
        break;
    case TargetTriple::AArch64Linux:
        defineObjectMacro("__aarch64__", "1");
        defineObjectMacro("__LP64__", "1");
        defineObjectMacro("_LP64", "1");
        defineObjectMacro("__CHAR_UNSIGNED__", "1");
        defineObjectMacro("__linux__", "1");
        defineObjectMacro("__unix__", "1");
        defineObjectMacro("__ELF__", "1");
        break;
    case TargetTriple::AArch64MacOS:
        defineObjectMacro("__aarch64__", "1");
        defineObjectMacro("__LP64__", "1");
        defineObjectMacro("_LP64", "1");
        defineObjectMacro("__APPLE__", "1");
        defineObjectMacro("__MACH__", "1");
        break;
    }

    // Dynamic builtin macros expanded at each invocation site.
    for (const char *name : {"__LINE__", "__FILE__", "__COUNTER__"})
    {
        MacroDef b;
        b.name = name;
        b.isBuiltin = true;
        macros_[name] = std::make_shared<const MacroDef>(std::move(b));
    }

    // Apply CLI -D / -U actions in exact command-line order.
    for (const auto &act : opts_.macroActions)
    {
        if (act.isDefine)
            applyCliDefine(act.name, act.value);
        else
            applyCliUndef(act.name);
    }
}

std::vector<PPToken> Preprocessor::tokenize(const std::string &rawSrc, const std::string &filename,
                                            int64_t startLine, bool suppressErrors)
{
    const std::string src = normalizeLineEndings(rawSrc);
    const SharedFileName filePtr = internFile(filename);
    Phase2Scanner sc(src, startLine);
    std::vector<PPToken> tokens;

    auto scanQuotedLiteral =
        [&](std::string prefix, int64_t tokLine, int tokCol, bool tokLeadSpace, bool tokAtBOL)
    {
        const char quote = sc.advance();
        std::string lit = std::move(prefix);
        lit.push_back(quote);
        while (!sc.atEnd() && sc.peek() != '\n')
        {
            const char ch = sc.advance();
            lit.push_back(ch);
            if (ch == '\\' && !sc.atEnd() && sc.peek() != '\n')
            {
                lit.push_back(sc.advance());
            }
            else if (ch == quote)
            {
                break;
            }
        }
        PPToken tok;
        tok.kind = (quote == '"') ? PPTokenKind::StringLit : PPTokenKind::CharLit;
        tok.text = std::move(lit);
        tok.file = filePtr;
        tok.line = tokLine;
        tok.col = tokCol;
        tok.leadingSpace = tokLeadSpace;
        tok.atBOL = tokAtBOL;
        tokens.push_back(std::move(tok));
    };

    bool atBOL = true;
    bool leadingSpace = false;

    while (!sc.atEnd())
    {
        const char c = sc.peek();

        // Horizontal whitespace.
        if (c == ' ' || c == '\t' || c == '\v' || c == '\f')
        {
            leadingSpace = true;
            sc.advance();
            continue;
        }

        // Line break.
        if (c == '\n')
        {
            PPToken nl;
            nl.kind = PPTokenKind::Newline;
            nl.text = "\n";
            nl.file = filePtr;
            nl.line = sc.line();
            nl.col = sc.col();
            nl.atBOL = atBOL;
            tokens.push_back(std::move(nl));
            sc.advance();
            atBOL = true;
            leadingSpace = false;
            continue;
        }

        // Comments: replaced by a single space per translation phase 3.
        if (c == '/' && sc.peekNext() == '/')
        {
            sc.advance();
            sc.advance();
            while (!sc.atEnd() && sc.peek() != '\n')
                sc.advance();
            leadingSpace = true;
            continue;
        }
        if (c == '/' && sc.peekNext() == '*')
        {
            const int64_t startL = sc.line();
            const int startC = sc.col();
            sc.advance();
            sc.advance();
            bool closed = false;
            while (!sc.atEnd())
            {
                if (sc.peek() == '*' && sc.peekNext() == '/')
                {
                    sc.advance();
                    sc.advance();
                    closed = true;
                    break;
                }
                sc.advance();
            }
            if (!closed && !suppressErrors)
                error(startL, startC, "unterminated block comment", filename);
            leadingSpace = true;
            continue;
        }

        const int64_t tokLine = sc.line();
        const int tokCol = sc.col();

        // Prefixed string or character literal: u8"...", u8'...', L"...", u"...", U"...", L'...',
        // u'...', U'...'.
        if (c == 'u' && sc.peekNext() == '8' && (sc.peekAt(2) == '"' || sc.peekAt(2) == '\''))
        {
            std::string prefix;
            prefix.push_back(sc.advance());
            prefix.push_back(sc.advance());
            scanQuotedLiteral(std::move(prefix), tokLine, tokCol, leadingSpace, atBOL);
            atBOL = false;
            leadingSpace = false;
            continue;
        }
        if ((c == 'L' || c == 'u' || c == 'U') && (sc.peekNext() == '"' || sc.peekNext() == '\''))
        {
            std::string prefix(1, sc.advance());
            scanQuotedLiteral(std::move(prefix), tokLine, tokCol, leadingSpace, atBOL);
            atBOL = false;
            leadingSpace = false;
            continue;
        }

        // Identifier.
        if (isIdentStart(c))
        {
            std::string ident;
            while (!sc.atEnd() && isIdentContinue(sc.peek()))
                ident.push_back(sc.advance());
            PPToken tok;
            tok.kind = PPTokenKind::Ident;
            tok.text = std::move(ident);
            tok.file = filePtr;
            tok.line = tokLine;
            tok.col = tokCol;
            tok.leadingSpace = leadingSpace;
            tok.atBOL = atBOL;
            tokens.push_back(std::move(tok));
            atBOL = false;
            leadingSpace = false;
            continue;
        }

        // Preprocessing number: digit, or '.' followed by digit.
        if (isDigit(c) || (c == '.' && isDigit(sc.peekNext())))
        {
            std::string num;
            num.push_back(sc.advance());
            while (!sc.atEnd())
            {
                const char cur = sc.peek();
                if (isIdentContinue(cur) || cur == '.')
                {
                    num.push_back(sc.advance());
                    if ((cur == 'e' || cur == 'E' || cur == 'p' || cur == 'P') && !sc.atEnd() &&
                        (sc.peek() == '+' || sc.peek() == '-'))
                    {
                        num.push_back(sc.advance());
                    }
                }
                else
                {
                    break;
                }
            }
            PPToken tok;
            tok.kind = PPTokenKind::Number;
            tok.text = std::move(num);
            tok.file = filePtr;
            tok.line = tokLine;
            tok.col = tokCol;
            tok.leadingSpace = leadingSpace;
            tok.atBOL = atBOL;
            tokens.push_back(std::move(tok));
            atBOL = false;
            leadingSpace = false;
            continue;
        }

        // Unprefixed string or character literal.
        if (c == '"' || c == '\'')
        {
            scanQuotedLiteral({}, tokLine, tokCol, leadingSpace, atBOL);
            atBOL = false;
            leadingSpace = false;
            continue;
        }

        // Multi-character C punctuators (longest match first: 3-char, 2-char, 1-char).
        const char c1 = sc.peekNext();
        const char c2 = sc.peekAt(2);
        std::string punct;

        if ((c == '.' && c1 == '.' && c2 == '.') || (c == '<' && c1 == '<' && c2 == '=') ||
            (c == '>' && c1 == '>' && c2 == '='))
        {
            punct.push_back(sc.advance());
            punct.push_back(sc.advance());
            punct.push_back(sc.advance());
        }
        else if ((c == '#' && c1 == '#') || (c == '-' && c1 == '>') || (c == '+' && c1 == '+') ||
                 (c == '-' && c1 == '-') || (c == '<' && c1 == '<') || (c == '>' && c1 == '>') ||
                 (c == '<' && c1 == '=') || (c == '>' && c1 == '=') || (c == '=' && c1 == '=') ||
                 (c == '!' && c1 == '=') || (c == '&' && c1 == '&') || (c == '|' && c1 == '|') ||
                 (c == '+' && c1 == '=') || (c == '-' && c1 == '=') || (c == '*' && c1 == '=') ||
                 (c == '/' && c1 == '=') || (c == '%' && c1 == '=') || (c == '&' && c1 == '=') ||
                 (c == '^' && c1 == '=') || (c == '|' && c1 == '='))
        {
            punct.push_back(sc.advance());
            punct.push_back(sc.advance());
        }
        else
        {
            static const std::string kSinglePunct = "()[]{}.,;?:~+-*/%&|^!=<>#";
            if (kSinglePunct.find(c) != std::string::npos)
            {
                punct.push_back(sc.advance());
            }
            else
            {
                // Preserve unknown single characters (e.g. '@', '`', '\') as Other
                // so downstream lexer diagnostics fire identically.
                PPToken tok;
                tok.kind = PPTokenKind::Other;
                tok.text.push_back(sc.advance());
                tok.file = filePtr;
                tok.line = tokLine;
                tok.col = tokCol;
                tok.leadingSpace = leadingSpace;
                tok.atBOL = atBOL;
                tokens.push_back(std::move(tok));
                atBOL = false;
                leadingSpace = false;
                continue;
            }
        }

        PPToken tok;
        tok.kind = PPTokenKind::Punct;
        tok.text = std::move(punct);
        tok.file = filePtr;
        tok.line = tokLine;
        tok.col = tokCol;
        tok.leadingSpace = leadingSpace;
        tok.atBOL = atBOL;
        tokens.push_back(std::move(tok));
        atBOL = false;
        leadingSpace = false;
    }

    return tokens;
}

std::optional<std::string> Preprocessor::findBuiltinHeader(const std::string &name)
{
    if (name == "stdio.h")
    {
        return "#ifndef __CC89_STDIO_H\n"
               "#define __CC89_STDIO_H\n"
               "#ifndef NULL\n"
               "#define NULL ((void *)0)\n"
               "#endif\n"
               "#define EOF (-1)\n"
               "int printf(char *fmt, ...);\n"
               "int sprintf(char *buf, char *fmt, ...);\n"
               "int snprintf(char *buf, unsigned long n, char *fmt, ...);\n"
               "int scanf(char *fmt, ...);\n"
               "int puts(char *s);\n"
               "int putchar(int c);\n"
               "int getchar(void);\n"
               "#endif\n";
    }
    if (name == "stdlib.h")
    {
        return "#ifndef __CC89_STDLIB_H\n"
               "#define __CC89_STDLIB_H\n"
               "#ifndef NULL\n"
               "#define NULL ((void *)0)\n"
               "#endif\n"
               "#define EXIT_SUCCESS 0\n"
               "#define EXIT_FAILURE 1\n"
               "void *malloc(unsigned long size);\n"
               "void *calloc(unsigned long n, unsigned long size);\n"
               "void *realloc(void *p, unsigned long size);\n"
               "void free(void *p);\n"
               "void exit(int status);\n"
               "void abort(void);\n"
               "int abs(int x);\n"
               "long labs(long x);\n"
               "int atoi(char *s);\n"
               "#endif\n";
    }
    if (name == "string.h")
    {
        return "#ifndef __CC89_STRING_H\n"
               "#define __CC89_STRING_H\n"
               "#ifndef NULL\n"
               "#define NULL ((void *)0)\n"
               "#endif\n"
               "void *memcpy(void *dst, void *src, unsigned long n);\n"
               "void *memmove(void *dst, void *src, unsigned long n);\n"
               "void *memset(void *dst, int c, unsigned long n);\n"
               "int memcmp(void *a, void *b, unsigned long n);\n"
               "unsigned long strlen(char *s);\n"
               "int strcmp(char *a, char *b);\n"
               "int strncmp(char *a, char *b, unsigned long n);\n"
               "char *strcpy(char *dst, char *src);\n"
               "char *strncpy(char *dst, char *src, unsigned long n);\n"
               "char *strcat(char *dst, char *src);\n"
               "char *strchr(char *s, int c);\n"
               "#endif\n";
    }
    if (name == "stddef.h")
    {
        return "#ifndef __CC89_STDDEF_H\n"
               "#define __CC89_STDDEF_H\n"
               "#ifndef NULL\n"
               "#define NULL ((void *)0)\n"
               "#endif\n"
               "#define offsetof(type, member) ((unsigned long)&(((type *)0)->member))\n"
               "#endif\n";
    }
    if (name == "limits.h")
    {
        return "#ifndef __CC89_LIMITS_H\n"
               "#define __CC89_LIMITS_H\n"
               "#define CHAR_BIT 8\n"
               "#define SCHAR_MIN (-128)\n"
               "#define SCHAR_MAX 127\n"
               "#define UCHAR_MAX 255\n"
               "#ifdef __CHAR_UNSIGNED__\n"
               "#define CHAR_MIN 0\n"
               "#define CHAR_MAX UCHAR_MAX\n"
               "#else\n"
               "#define CHAR_MIN SCHAR_MIN\n"
               "#define CHAR_MAX SCHAR_MAX\n"
               "#endif\n"
               "#define SHRT_MIN (-32768)\n"
               "#define SHRT_MAX 32767\n"
               "#define USHRT_MAX 65535\n"
               "#define INT_MIN (-2147483647 - 1)\n"
               "#define INT_MAX 2147483647\n"
               "#define UINT_MAX 4294967295U\n"
               "#define LONG_MIN (-9223372036854775807L - 1L)\n"
               "#define LONG_MAX 9223372036854775807L\n"
               "#define ULONG_MAX 18446744073709551615UL\n"
               "#endif\n";
    }
    if (name == "assert.h")
    {
        return "#ifdef NDEBUG\n"
               "#define assert(expr) ((void)0)\n"
               "#else\n"
               "void abort(void);\n"
               "#define assert(expr) ((expr) ? (void)0 : abort())\n"
               "#endif\n";
    }
    if (name == "math.h")
    {
        return "#ifndef __CC89_MATH_H\n"
               "#define __CC89_MATH_H\n"
               "double fabs(double x);\n"
               "double sqrt(double x);\n"
               "double floor(double x);\n"
               "double ceil(double x);\n"
               "#endif\n";
    }
    if (name == "stdbool.h")
    {
        return "#ifndef __CC89_STDBOOL_H\n"
               "#define __CC89_STDBOOL_H\n"
               "#define bool int\n"
               "#define true 1\n"
               "#define false 0\n"
               "#define __bool_true_false_are_defined 1\n"
               "#endif\n";
    }
    if (name == "stdint.h")
    {
        return "#ifndef __CC89_STDINT_H\n"
               "#define __CC89_STDINT_H\n"
               "#define INT8_MIN (-128)\n"
               "#define INT8_MAX 127\n"
               "#define UINT8_MAX 255\n"
               "#define INT16_MIN (-32768)\n"
               "#define INT16_MAX 32767\n"
               "#define UINT16_MAX 65535\n"
               "#define INT32_MIN (-2147483647 - 1)\n"
               "#define INT32_MAX 2147483647\n"
               "#define UINT32_MAX 4294967295U\n"
               "#define INT64_MIN (-9223372036854775807L - 1L)\n"
               "#define INT64_MAX 9223372036854775807L\n"
               "#define UINT64_MAX 18446744073709551615UL\n"
               "#define SIZE_MAX 18446744073709551615UL\n"
               "#endif\n";
    }
    if (name == "stdarg.h" || name == "wchar.h")
    {
        return "";
    }
    return std::nullopt;
}

std::optional<std::string> Preprocessor::resolveIncludePath(const std::string &headerName,
                                                            bool isAngled,
                                                            const std::string &currentDir) const
{
    namespace fs = std::filesystem;
    if (fs::path(headerName).is_absolute())
    {
        if (isRegularFileNoThrow(headerName))
            return headerName;
        return std::nullopt;
    }

    auto tryDir = [&](const std::string &dir) -> std::optional<std::string>
    {
        if (dir.empty())
            return std::nullopt;
        const fs::path candidate = fs::path(dir) / headerName;
        if (isRegularFileNoThrow(candidate))
            return candidate.string();
        return std::nullopt;
    };

    if (!isAngled)
    {
        if (auto p = tryDir(currentDir))
            return p;
    }
    for (const auto &dir : opts_.includeDirs)
    {
        if (auto p = tryDir(dir))
            return p;
    }
    for (const auto &dir : opts_.systemIncludeDirs)
    {
        if (auto p = tryDir(dir))
            return p;
    }
    return std::nullopt;
}

void Preprocessor::handleDefine(const std::vector<PPToken> &lineTokens)
{
    // lineTokens: [0]='#', [1]='define', [2]=NAME, ...
    if (lineTokens.size() < 3 || lineTokens[2].kind != PPTokenKind::Ident)
    {
        const auto &loc = lineTokens.size() >= 2 ? lineTokens[1] : lineTokens[0];
        error(loc.line, loc.col, "expected macro name after #define", loc.fileName());
        return;
    }

    if (lineTokens[2].text == "defined")
    {
        error(lineTokens[2].line, lineTokens[2].col, "'defined' cannot be used as a macro name",
              lineTokens[2].fileName());
        return;
    }

    MacroDef macro;
    macro.name = lineTokens[2].text;
    size_t bodyStart = 3;

    // Function-like macro iff '(' immediately follows the macro name with NO space.
    if (bodyStart < lineTokens.size() && lineTokens[bodyStart].isPunct("(") &&
        !lineTokens[bodyStart].leadingSpace)
    {
        macro.isFunctionLike = true;
        ++bodyStart; // consume '('
        bool closed = false;
        bool expectParam = true;
        bool sawComma = false;
        std::unordered_set<std::string> seenParams;

        while (bodyStart < lineTokens.size())
        {
            const auto &t = lineTokens[bodyStart];
            if (t.isPunct(")"))
            {
                if (sawComma && expectParam)
                {
                    error(t.line, t.col, "expected parameter name after ',' in macro definition",
                          t.fileName());
                    return;
                }
                ++bodyStart;
                closed = true;
                break;
            }
            if (!expectParam)
            {
                if (t.isPunct(","))
                {
                    ++bodyStart;
                    expectParam = true;
                    sawComma = true;
                    continue;
                }
                error(t.line, t.col, "expected ',' or ')' in macro parameter list", t.fileName());
                return;
            }
            if (t.isPunct("..."))
            {
                macro.isVariadic = true;
                macro.variadicParam = "__VA_ARGS__";
                ++bodyStart;
                if (bodyStart >= lineTokens.size() || !lineTokens[bodyStart].isPunct(")"))
                {
                    error(t.line, t.col, "'...' must be the last parameter in a variadic macro",
                          t.fileName());
                    return;
                }
                ++bodyStart;
                closed = true;
                break;
            }
            if (t.kind != PPTokenKind::Ident)
            {
                error(t.line, t.col, "expected parameter name in macro definition", t.fileName());
                return;
            }
            if (t.text == "__VA_ARGS__")
            {
                error(t.line, t.col, "'__VA_ARGS__' cannot be used as a macro parameter name",
                      t.fileName());
                return;
            }
            if (!seenParams.insert(t.text).second)
            {
                error(t.line, t.col, "duplicate macro parameter '" + t.text + "'", t.fileName());
                return;
            }
            ++bodyStart;
            // Support GNU named variadic extension `args...`: store the variadic
            // parameter separately from fixed `params`.
            if (bodyStart < lineTokens.size() && lineTokens[bodyStart].isPunct("..."))
            {
                macro.isVariadic = true;
                macro.variadicParam = t.text;
                ++bodyStart;
                if (bodyStart >= lineTokens.size() || !lineTokens[bodyStart].isPunct(")"))
                {
                    error(t.line, t.col, "'...' must be followed by ')'", t.fileName());
                    return;
                }
                ++bodyStart;
                closed = true;
                break;
            }
            macro.params.push_back(t.text);
            expectParam = false;
        }

        if (!closed)
        {
            error(lineTokens[2].line, lineTokens[2].col, "unterminated macro parameter list",
                  lineTokens[2].fileName());
            return;
        }
    }

    for (size_t i = bodyStart; i < lineTokens.size(); ++i)
    {
        if (lineTokens[i].kind != PPTokenKind::Newline)
        {
            PPToken tok = lineTokens[i];
            tok.isPasteOp = tok.isPunct("##");
            macro.body.push_back(std::move(tok));
        }
    }
    if (!macro.body.empty())
        macro.body.front().leadingSpace = false;

    // Validate ## placement (cannot appear at start or end of replacement list).
    if (!macro.body.empty() && (macro.body.front().isPasteOp || macro.body.back().isPasteOp))
    {
        error(lineTokens[2].line, lineTokens[2].col,
              "'##' cannot appear at either end of a macro expansion", lineTokens[2].fileName());
        return;
    }

    // Validate function-like '#' stringification operands at definition time
    // (C99 §6.10.3.2p1) and reject __VA_ARGS__ in non-variadic macros.
    auto isMacroParam = [&](const std::string &id) -> bool
    {
        if (macro.isVariadic && macro.variadicParam && id == *macro.variadicParam)
            return true;
        return std::find(macro.params.begin(), macro.params.end(), id) != macro.params.end();
    };

    for (size_t i = 0; i < macro.body.size(); ++i)
    {
        const auto &bt = macro.body[i];
        if (macro.isFunctionLike && bt.isPunct("#"))
        {
            if (i + 1 >= macro.body.size() || macro.body[i + 1].kind != PPTokenKind::Ident ||
                !isMacroParam(macro.body[i + 1].text))
            {
                error(bt.line, bt.col, "'#' is not followed by a macro parameter", bt.fileName());
                return;
            }
            ++i; // skip validated parameter operand
            continue;
        }
        if (bt.isIdent("__VA_ARGS__") &&
            (!macro.isVariadic || !macro.variadicParam || *macro.variadicParam != "__VA_ARGS__"))
        {
            error(bt.line, bt.col, "'__VA_ARGS__' can only appear in a variadic macro",
                  bt.fileName());
            return;
        }
    }

    const std::string macroName = macro.name;
    macros_[macroName] = std::make_shared<const MacroDef>(std::move(macro));
}

void Preprocessor::handleUndef(const std::vector<PPToken> &lineTokens)
{
    if (lineTokens.size() < 3 || lineTokens[2].kind != PPTokenKind::Ident)
    {
        const auto &loc = lineTokens.size() >= 2 ? lineTokens[1] : lineTokens[0];
        error(loc.line, loc.col, "expected macro name after #undef", loc.fileName());
        return;
    }
    if (lineTokens[2].text == "defined")
    {
        error(lineTokens[2].line, lineTokens[2].col, "'defined' cannot be used as a macro name",
              lineTokens[2].fileName());
        return;
    }
    macros_.erase(lineTokens[2].text);
}

void Preprocessor::handleInclude(const std::vector<PPToken> &lineTokens,
                                 const std::string &currentDir, std::vector<PPToken> &out)
{
    const auto &loc = lineTokens.size() >= 2 ? lineTokens[1] : lineTokens[0];
    if (lineTokens.size() < 3)
    {
        error(loc.line, loc.col, "expected filename after #include", loc.fileName());
        return;
    }

    auto parseHeaderSpec = [&](const std::vector<PPToken> &toks, std::string &headerName,
                               bool &isAngled) -> bool
    {
        if (toks.empty())
            return false;
        if (toks[0].kind == PPTokenKind::StringLit && toks[0].text.size() >= 2 &&
            toks[0].text.front() == '"' && toks[0].text.back() == '"')
        {
            headerName = toks[0].text.substr(1, toks[0].text.size() - 2);
            isAngled = false;
            return true;
        }
        if (toks[0].isPunct("<"))
        {
            std::string name;
            for (size_t i = 1; i < toks.size(); ++i)
            {
                if (toks[i].isPunct(">"))
                {
                    headerName = std::move(name);
                    isAngled = true;
                    return !headerName.empty();
                }
                if (i > 1 && toks[i].leadingSpace)
                    name.push_back(' ');
                name += toks[i].text;
            }
            return false;
        }
        return false;
    };

    std::vector<PPToken> argTokens(lineTokens.begin() + 2, lineTokens.end());
    std::string headerName;
    bool isAngled = false;
    if (!parseHeaderSpec(argTokens, headerName, isAngled))
    {
        // Computed #include: expand macros on the directive line, then parse.
        auto expanded = expandTokens(argTokens, /*allowMultilineArgs=*/false);
        if (!parseHeaderSpec(expanded, headerName, isAngled))
        {
            error(loc.line, loc.col, "expected \"FILENAME\" or <FILENAME> after #include",
                  loc.fileName());
            return;
        }
    }

    // For angled includes, check user -I dirs first, then bundled builtin
    // headers (when enabled), then system include dirs. For quoted includes,
    // check currentDir -> -I dirs -> bundled builtin headers -> system dirs.
    std::string headerSrc;
    std::string resolvedFile = headerName;
    std::string resolvedDir = currentDir;
    std::string fileKey;
    bool found = false;
    bool isBuiltin = false;

    auto tryFile = [&](const std::filesystem::path &p) -> bool
    {
        if (!isRegularFileNoThrow(p))
            return false;
        resolvedFile = p.string();
        resolvedDir = dirOfPath(resolvedFile);
        fileKey = canonicalFileKey(resolvedFile);
        return true;
    };

    if (!isAngled)
        found = tryFile(std::filesystem::path(currentDir) / headerName);

    if (!found)
    {
        for (const auto &dir : opts_.includeDirs)
        {
            if (tryFile(std::filesystem::path(dir) / headerName))
            {
                found = true;
                break;
            }
        }
    }

    if (!found && opts_.useBuiltinHeaders)
    {
        if (auto builtin = findBuiltinHeader(headerName))
        {
            headerSrc = std::move(*builtin);
            resolvedFile = "<" + headerName + ">";
            resolvedDir = ".";
            fileKey = "<builtin:" + headerName + ">";
            isBuiltin = true;
            found = true;
        }
    }

    if (!found)
    {
        if (auto path = resolveIncludePath(headerName, isAngled, currentDir))
        {
            resolvedFile = *path;
            resolvedDir = dirOfPath(resolvedFile);
            fileKey = canonicalFileKey(resolvedFile);
            found = true;
        }
    }

    if (!found)
    {
        error(loc.line, loc.col, "cannot open included file: '" + headerName + "'", loc.fileName());
        return;
    }

    if (pragmaOnceFiles_.count(fileKey) > 0)
    {
        PPToken nl;
        nl.kind = PPTokenKind::Newline;
        nl.text = "\n";
        nl.file = loc.file;
        nl.line = loc.line;
        out.push_back(std::move(nl));
        return;
    }

    if (includeDepth_ >= kMaxIncludeDepth)
    {
        error(loc.line, loc.col, "#include nesting too deep", loc.fileName());
        fatalAborted_ = true;
        return;
    }

    if (!isBuiltin)
    {
        bool readOk = false;
        headerSrc = readFileContents(resolvedFile, readOk);
        if (!readOk)
        {
            error(loc.line, loc.col, "cannot open included file: '" + headerName + "'",
                  loc.fileName());
            return;
        }
    }

    diag_.registerSource(resolvedFile, headerSrc);

    {
        IncludeDepthGuard guard(includeDepth_);
        auto incTokens = tokenize(headerSrc, resolvedFile, 1);
        processFileTokens(incTokens, resolvedDir, resolvedFile, fileKey, out);
    }

    // Ensure a newline separates included contents from what follows.
    PPToken nl;
    nl.kind = PPTokenKind::Newline;
    nl.text = "\n";
    nl.file = loc.file;
    nl.line = loc.line;
    out.push_back(std::move(nl));
}

void Preprocessor::handleLine(const std::vector<PPToken> &lineTokens, int64_t physLine,
                              SharedFileName &logicalFile, int64_t &lineDelta)
{
    const auto &loc = lineTokens.size() >= 2 ? lineTokens[1] : lineTokens[0];
    if (lineTokens.size() < 3)
    {
        error(loc.line, loc.col, "expected line number after #line", loc.fileName());
        return;
    }
    std::vector<PPToken> argTokens(lineTokens.begin() + 2, lineTokens.end());
    auto expanded = expandTokens(argTokens, /*allowMultilineArgs=*/false);
    if (expanded.empty() || expanded[0].kind != PPTokenKind::Number)
    {
        error(loc.line, loc.col, "expected integer line number after #line", loc.fileName());
        return;
    }

    // Strict decimal-digits-only check per C99 §6.10.4p3 (range 1..2147483647).
    const std::string &numStr = expanded[0].text;
    const bool allDigits = !numStr.empty() && std::all_of(numStr.begin(), numStr.end(), isDigit);
    int64_t targetLine = 0;
    const auto [ptr, ec] =
        std::from_chars(numStr.data(), numStr.data() + numStr.size(), targetLine);
    if (!allDigits || ec != std::errc{} || ptr != numStr.data() + numStr.size() || targetLine < 1 ||
        targetLine > 2147483647LL)
    {
        error(loc.line, loc.col, "invalid line number in #line directive", loc.fileName());
        return;
    }

    if (expanded.size() > 2)
    {
        error(expanded[2].line, expanded[2].col, "extra tokens at end of #line directive",
              expanded[2].fileName());
        return;
    }
    if (expanded.size() == 2)
    {
        const auto &fn = expanded[1];
        if (fn.kind != PPTokenKind::StringLit || fn.text.size() < 2 || fn.text.front() != '"' ||
            fn.text.back() != '"')
        {
            error(fn.line, fn.col, "expected string literal filename in #line directive",
                  fn.fileName());
            return;
        }
        logicalFile = internFile(unescapeCString(fn.text.substr(1, fn.text.size() - 2)));
    }

    // Compute delta against the physical line number (before applying any prior
    // lineDelta) so consecutive #line directives never compound old offsets.
    lineDelta = targetLine - (physLine + 1);
}

void Preprocessor::handleGnuLineMarker(const std::vector<PPToken> &lineTokens, int64_t physLine,
                                       SharedFileName &logicalFile, int64_t &lineDelta)
{
    // GNU linemarker syntax: `# <line> ["<filename>" [flags...]]` (used in .i files).
    const auto &numTok = lineTokens[1];
    const std::string &numStr = numTok.text;
    const bool allDigits = !numStr.empty() && std::all_of(numStr.begin(), numStr.end(), isDigit);
    int64_t targetLine = 0;
    const auto [ptr, ec] =
        std::from_chars(numStr.data(), numStr.data() + numStr.size(), targetLine);
    // GCC 11+ emits `# 0 "file.c"` / `# 0 "<built-in>"` in .i files; allow >= 0.
    if (!allDigits || ec != std::errc{} || ptr != numStr.data() + numStr.size() || targetLine < 0 ||
        targetLine > 2147483647LL)
    {
        error(numTok.line, numTok.col, "invalid line number in linemarker", numTok.fileName());
        return;
    }

    if (lineTokens.size() >= 3)
    {
        const auto &fn = lineTokens[2];
        if (fn.kind == PPTokenKind::StringLit && fn.text.size() >= 2 && fn.text.front() == '"' &&
            fn.text.back() == '"')
        {
            logicalFile = internFile(unescapeCString(fn.text.substr(1, fn.text.size() - 2)));
        }
    }

    lineDelta = targetLine - (physLine + 1);
}

void Preprocessor::handlePragma(const std::vector<PPToken> &lineTokens,
                                const std::string &physicalFileKey)
{
    if (lineTokens.size() < 3 || lineTokens[2].kind != PPTokenKind::Ident)
        return;

    const std::string &name = lineTokens[2].text;
    if (name == "once")
    {
        if (!physicalFileKey.empty())
            pragmaOnceFiles_.insert(physicalFileKey);
        return;
    }

    if (name == "push_macro" || name == "pop_macro")
    {
        // GCC/Clang/MSVC syntax: #pragma push_macro("NAME") / pop_macro("NAME").
        // Identifiers inside these pragmas are intentionally not macro-expanded.
        if (lineTokens.size() < 6 || !lineTokens[3].isPunct("(") ||
            lineTokens[4].kind != PPTokenKind::StringLit || !lineTokens[5].isPunct(")"))
            return;

        const std::string &lit = lineTokens[4].text;
        if (lit.size() < 2 || lit.front() != '"' || lit.back() != '"')
            return;

        const std::string macroName = lit.substr(1, lit.size() - 2);
        if (macroName.empty())
            return;

        if (name == "push_macro")
        {
            auto it = macros_.find(macroName);
            if (it != macros_.end())
                macroStacks_[macroName].push_back(it->second);
            else
                macroStacks_[macroName].push_back(nullptr);
        }
        else
        {
            auto stackIt = macroStacks_.find(macroName);
            if (stackIt != macroStacks_.end() && !stackIt->second.empty())
            {
                auto saved = std::move(stackIt->second.back());
                stackIt->second.pop_back();
                if (saved)
                    macros_[macroName] = std::move(saved);
                else
                    macros_.erase(macroName);
            }
        }
    }
}

void Preprocessor::handleDirective(const std::vector<PPToken> &lineTokens, int64_t physLine,
                                   const std::string &currentDir,
                                   const std::string &physicalFileKey, SharedFileName &logicalFile,
                                   int64_t &lineDelta, std::vector<CondFrame> &condStack,
                                   std::vector<PPToken> &out)
{
    // Null directive: lone '#' on a line.
    if (lineTokens.size() < 2)
        return;

    const PPToken &dirTok = lineTokens[1];
    const bool active = condStack.empty() || condStack.back().thisActive;

    // Conditional directives are processed even inside inactive branches to keep
    // nesting balanced.
    if (dirTok.kind == PPTokenKind::Ident)
    {
        const std::string &dir = dirTok.text;
        if (dir == "ifdef" || dir == "ifndef")
        {
            CondFrame f;
            f.parentActive = active;
            f.line = dirTok.line;
            f.file = dirTok.file;
            if (!active)
            {
                f.thisActive = false;
                f.anyTaken = true;
            }
            else
            {
                if (lineTokens.size() < 3 || lineTokens[2].kind != PPTokenKind::Ident)
                {
                    error(dirTok.line, dirTok.col, "expected macro name after #" + dir,
                          dirTok.fileName());
                    f.thisActive = false;
                }
                else
                {
                    const bool isDef = macros_.find(lineTokens[2].text) != macros_.end();
                    f.thisActive = (dir == "ifdef") ? isDef : !isDef;
                }
                f.anyTaken = f.thisActive;
            }
            condStack.push_back(std::move(f));
            return;
        }
        if (dir == "if")
        {
            CondFrame f;
            f.parentActive = active;
            f.line = dirTok.line;
            f.file = dirTok.file;
            if (!active)
            {
                f.thisActive = false;
                f.anyTaken = true;
            }
            else
            {
                std::vector<PPToken> expr(lineTokens.begin() + 2, lineTokens.end());
                f.thisActive = evalIfCondition(expr, dirTok.line, dirTok.col, dirTok.fileName());
                f.anyTaken = f.thisActive;
            }
            condStack.push_back(std::move(f));
            return;
        }
        if (dir == "elif")
        {
            if (condStack.empty())
            {
                error(dirTok.line, dirTok.col, "#elif without matching #if", dirTok.fileName());
                return;
            }
            CondFrame &f = condStack.back();
            if (f.sawElse)
            {
                error(dirTok.line, dirTok.col, "#elif after #else", dirTok.fileName());
                f.thisActive = false;
                return;
            }
            if (!f.parentActive || f.anyTaken)
            {
                f.thisActive = false;
            }
            else
            {
                std::vector<PPToken> expr(lineTokens.begin() + 2, lineTokens.end());
                f.thisActive = evalIfCondition(expr, dirTok.line, dirTok.col, dirTok.fileName());
                if (f.thisActive)
                    f.anyTaken = true;
            }
            return;
        }
        if (dir == "else")
        {
            if (condStack.empty())
            {
                error(dirTok.line, dirTok.col, "#else without matching #if", dirTok.fileName());
                return;
            }
            CondFrame &f = condStack.back();
            if (f.sawElse)
            {
                error(dirTok.line, dirTok.col, "duplicate #else", dirTok.fileName());
                f.thisActive = false;
                return;
            }
            f.sawElse = true;
            f.thisActive = f.parentActive && !f.anyTaken;
            f.anyTaken = true;
            return;
        }
        if (dir == "endif")
        {
            if (condStack.empty())
            {
                error(dirTok.line, dirTok.col, "#endif without matching #if", dirTok.fileName());
                return;
            }
            condStack.pop_back();
            return;
        }
    }

    // All non-conditional directives are ignored in inactive branches.
    if (!active)
        return;

    // GNU linemarker directive: `# <line> ["<file>" [flags...]]`.
    if (dirTok.kind == PPTokenKind::Number)
    {
        handleGnuLineMarker(lineTokens, physLine, logicalFile, lineDelta);
        return;
    }

    if (dirTok.kind != PPTokenKind::Ident)
    {
        error(dirTok.line, dirTok.col, "invalid preprocessing directive", dirTok.fileName());
        return;
    }

    const std::string &dir = dirTok.text;
    if (dir == "define")
    {
        handleDefine(lineTokens);
    }
    else if (dir == "undef")
    {
        handleUndef(lineTokens);
    }
    else if (dir == "include")
    {
        handleInclude(lineTokens, currentDir, out);
    }
    else if (dir == "line")
    {
        handleLine(lineTokens, physLine, logicalFile, lineDelta);
    }
    else if (dir == "pragma")
    {
        handlePragma(lineTokens, physicalFileKey);
    }
    else if (dir == "error")
    {
        std::string msg;
        for (size_t i = 2; i < lineTokens.size(); ++i)
        {
            if (i > 2 && lineTokens[i].leadingSpace)
                msg.push_back(' ');
            msg += lineTokens[i].text;
        }
        error(dirTok.line, dirTok.col, "#error " + msg, dirTok.fileName());
    }
    else if (dir == "warning")
    {
        std::string msg;
        for (size_t i = 2; i < lineTokens.size(); ++i)
        {
            if (i > 2 && lineTokens[i].leadingSpace)
                msg.push_back(' ');
            msg += lineTokens[i].text;
        }
        warn(dirTok.line, dirTok.col, "#warning " + msg, dirTok.fileName());
    }
    else
    {
        error(dirTok.line, dirTok.col, "unknown preprocessing directive '#" + dir + "'",
              dirTok.fileName());
    }
}

void Preprocessor::processFileTokens(const std::vector<PPToken> &tokens,
                                     const std::string &currentDir, const std::string &currentFile,
                                     const std::string &physicalFileKey, std::vector<PPToken> &out)
{
    std::vector<CondFrame> condStack;
    SharedFileName logicalFile = internFile(currentFile);
    int64_t lineDelta = 0;

    size_t i = 0;
    const size_t n = tokens.size();

    auto isActive = [&]() { return condStack.empty() || condStack.back().thisActive; };

    auto consumeDirective = [&](std::vector<PPToken> &dirOut)
    {
        std::vector<PPToken> dirLine;
        int64_t endPhysLine = tokens[i].line;
        while (i < n && tokens[i].kind != PPTokenKind::Newline)
        {
            endPhysLine = tokens[i].line;
            PPToken t = tokens[i++];
            t.file = logicalFile;
            t.line += lineDelta;
            dirLine.push_back(std::move(t));
        }
        if (i < n && tokens[i].kind == PPTokenKind::Newline)
        {
            endPhysLine = tokens[i].line;
            ++i;
        }
        handleDirective(dirLine, endPhysLine, currentDir, physicalFileKey, logicalFile, lineDelta,
                        condStack, dirOut);
        if (fatalAborted_)
            return;

        if (dirLine.size() < 2 || dirLine[1].text != "include")
        {
            PPToken nl;
            nl.kind = PPTokenKind::Newline;
            nl.text = "\n";
            nl.file = logicalFile;
            nl.line = endPhysLine + lineDelta;
            dirOut.push_back(std::move(nl));
        }
    };

    auto skipInactiveLine = [&](std::vector<PPToken> &lineOut)
    {
        const int64_t physLine = tokens[i].line;
        while (i < n && tokens[i].kind != PPTokenKind::Newline)
            ++i;
        if (i < n && tokens[i].kind == PPTokenKind::Newline)
            ++i;
        PPToken nl;
        nl.kind = PPTokenKind::Newline;
        nl.text = "\n";
        nl.file = logicalFile;
        nl.line = physLine + lineDelta;
        lineOut.push_back(std::move(nl));
    };

    // Refill callback passed to expandInto so directives (such as #ifdef/#else/
    // #endif) appearing inside multi-line function-like macro argument lists are
    // processed seamlessly while collecting arguments.
    RefillFn refillForMacroArgs = [&](std::deque<PPToken> &queue) -> bool
    {
        struct RefillScope
        {
            bool &flag;
            bool prev;
            explicit RefillScope(bool &f) : flag(f), prev(f) { flag = true; }
            ~RefillScope() { flag = prev; }
        } scope(inMacroArgRefill_);

        while (i < n && !fatalAborted_)
        {
            if (tokens[i].atBOL && tokens[i].isPunct("#"))
            {
                std::vector<PPToken> dirOut;
                consumeDirective(dirOut);
                if (fatalAborted_)
                    return false;
                bool addedNonNewline = false;
                for (auto &dt : dirOut)
                {
                    if (dt.kind != PPTokenKind::Newline)
                        addedNonNewline = true;
                    queue.push_back(std::move(dt));
                }
                if (addedNonNewline)
                    return true;
                continue;
            }
            if (!isActive())
            {
                std::vector<PPToken> ignored;
                skipInactiveLine(ignored);
                continue;
            }
            const size_t before = queue.size();
            while (i < n && !(tokens[i].atBOL && tokens[i].isPunct("#")))
            {
                PPToken t = tokens[i++];
                t.file = logicalFile;
                t.line += lineDelta;
                queue.push_back(std::move(t));
            }
            if (queue.size() > before)
                return true;
        }
        return false;
    };

    while (i < n)
    {
        if (fatalAborted_)
            return;

        // Directive line: '#' at beginning of line.
        if (tokens[i].atBOL && tokens[i].isPunct("#"))
        {
            consumeDirective(out);
            continue;
        }

        // Inactive branch: skip until the next newline, keeping line numbers aligned.
        if (!isActive())
        {
            skipInactiveLine(out);
            continue;
        }

        // Active non-directive chunk: collect until the next BOL '#' directive so
        // multi-line function-like macro invocations expand seamlessly.
        std::deque<PPToken> chunk;
        while (i < n && !(tokens[i].atBOL && tokens[i].isPunct("#")))
        {
            PPToken t = tokens[i++];
            t.file = logicalFile;
            t.line += lineDelta;
            chunk.push_back(std::move(t));
        }
        expandInto(chunk, out, /*allowMultilineArgs=*/true, /*inIfExpr=*/false, refillForMacroArgs);
    }

    if (!condStack.empty() && !fatalAborted_)
    {
        const auto &top = condStack.back();
        error(top.line, 1, "unterminated #if/#ifdef/#ifndef conditional",
              top.file ? *top.file : currentFile);
    }
}

std::vector<PPToken> Preprocessor::preprocessToTokens(const std::string &source,
                                                      const std::string &filename)
{
    diag_.registerSource(filename, source);
    auto rawTokens = tokenize(source, filename, 1);
    std::vector<PPToken> out;
    out.reserve(rawTokens.size());
    processFileTokens(rawTokens, dirOfPath(filename), filename, canonicalFileKey(filename), out);
    return out;
}

std::string Preprocessor::serialize(const std::vector<PPToken> &tokens, bool emitLineMarkers)
{
    std::string out;
    const PPToken *prev = nullptr;
    std::string curFile;
    int64_t curLine = 1;
    bool atLineStart = true;

    for (const auto &tok : tokens)
    {
        if (tok.kind == PPTokenKind::Placemarker || tok.kind == PPTokenKind::Eof)
            continue;
        if (tok.kind == PPTokenKind::Newline)
        {
            out.push_back('\n');
            ++curLine;
            atLineStart = true;
            prev = nullptr;
            continue;
        }
        if (emitLineMarkers)
        {
            const std::string &tokFile = tok.fileName();
            if (tokFile != curFile || tok.line != curLine)
            {
                if (!atLineStart)
                    out.push_back('\n');
                out += "# ";
                out += std::to_string(tok.line);
                if (!tokFile.empty())
                {
                    out += " \"";
                    out += escapeLineMarkerFile(tokFile);
                    out.push_back('"');
                }
                out.push_back('\n');
                curFile = tokFile;
                curLine = tok.line;
                atLineStart = true;
                prev = nullptr;
            }
        }
        if (prev != nullptr && (tok.leadingSpace || needsSeparator(*prev, tok)))
            out.push_back(' ');
        else if (atLineStart && (tok.isPunct("#") || tok.isPunct("##")))
            // Never let a macro-expanded '#' or '##' land in column 1 where the
            // lexer would misread `# <digits>` as a linemarker.
            out.push_back(' ');
        out += tok.text;
        atLineStart = false;
        prev = &tok;
    }
    return out;
}

std::string Preprocessor::preprocess(const std::string &source, const std::string &filename)
{
    return serialize(preprocessToTokens(source, filename), opts_.emitLineMarkers);
}

} // namespace cc::pp
