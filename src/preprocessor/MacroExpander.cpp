#include "preprocessor/Preprocessor.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <optional>
#include <vector>

namespace cc::pp
{
namespace
{

constexpr int kMaxExpandDepth = 256;
constexpr size_t kMaxExpansionSteps = 200000;
constexpr size_t kMaxExpansionTokens = 1000000;

bool hideSetContains(const HideSet &hs, const std::string &name)
{
    return hs && std::binary_search(hs->begin(), hs->end(), name);
}

HideSet hideSetIntersect(const HideSet &a, const HideSet &b)
{
    if (!a || !b || a->empty() || b->empty())
        return nullptr;
    if (a == b)
        return a;
    auto out = std::make_shared<std::vector<std::string>>();
    std::set_intersection(a->begin(), a->end(), b->begin(), b->end(), std::back_inserter(*out));
    return out->empty() ? nullptr : out;
}

HideSet hideSetUnion(const HideSet &a, const HideSet &b)
{
    if (!a || a->empty())
        return b;
    if (!b || b->empty())
        return a;
    if (a == b)
        return a;
    auto out = std::make_shared<std::vector<std::string>>();
    out->reserve(a->size() + b->size());
    std::set_union(a->begin(), a->end(), b->begin(), b->end(), std::back_inserter(*out));
    return out;
}

HideSet hideSetAdd(const HideSet &a, const std::string &name)
{
    if (hideSetContains(a, name))
        return a;
    auto out = std::make_shared<std::vector<std::string>>();
    if (!a)
    {
        out->push_back(name);
        return out;
    }
    out->reserve(a->size() + 1);
    auto it = std::lower_bound(a->begin(), a->end(), name);
    out->insert(out->end(), a->begin(), it);
    out->push_back(name);
    out->insert(out->end(), it, a->end());
    return out;
}

std::string escapeForStringLiteral(const std::string &raw)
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
            if (uc < 0x20 || uc == 0x7F)
            {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\%03o", static_cast<unsigned int>(uc));
                out += buf;
            }
            else
            {
                out.push_back(static_cast<char>(uc));
            }
            break;
        }
    }
    return out;
}

int findParamIndex(const MacroDef &macro, const std::string &name)
{
    if (macro.isVariadic && macro.variadicParam && name == *macro.variadicParam)
        return static_cast<int>(macro.params.size());
    for (size_t i = 0; i < macro.params.size(); ++i)
        if (macro.params[i] == name)
            return static_cast<int>(i);
    return -1;
}

// Trim leading/trailing newlines and normalize internal newlines in macro
// arguments to spaces (per ISO C 6.10.3).
std::vector<PPToken> cleanArgTokens(const std::vector<PPToken> &raw)
{
    std::vector<PPToken> out;
    bool pendingSpace = false;
    for (const auto &t : raw)
    {
        if (t.kind == PPTokenKind::Newline)
        {
            if (!out.empty())
                pendingSpace = true;
            continue;
        }
        PPToken copy = t;
        copy.atBOL = false;
        copy.isPasteOp = false;
        if (out.empty())
            copy.leadingSpace = false;
        else if (pendingSpace)
            copy.leadingSpace = true;
        pendingSpace = false;
        out.push_back(std::move(copy));
    }
    return out;
}

struct DepthGuard
{
    int &depth;
    explicit DepthGuard(int &d) : depth(d) { ++depth; }
    ~DepthGuard() { --depth; }
};

} // namespace

PPToken Preprocessor::stringify(const std::vector<PPToken> &argTokens, const PPToken &loc)
{
    std::string body;
    for (size_t i = 0; i < argTokens.size(); ++i)
    {
        const auto &t = argTokens[i];
        if (t.kind == PPTokenKind::Placemarker || t.kind == PPTokenKind::Newline)
            continue;
        if (i > 0 && t.leadingSpace && !body.empty())
            body.push_back(' ');
        if (t.kind == PPTokenKind::StringLit || t.kind == PPTokenKind::CharLit)
            body += escapeForStringLiteral(t.text);
        else
            body += t.text;
    }

    PPToken tok;
    tok.kind = PPTokenKind::StringLit;
    tok.text = "\"" + body + "\"";
    tok.file = loc.file;
    tok.line = loc.line;
    tok.col = loc.col;
    return tok;
}

PPToken Preprocessor::pastePair(const PPToken &lhs, const PPToken &rhs, const PPToken &loc)
{
    if (lhs.kind == PPTokenKind::Placemarker)
    {
        PPToken res = rhs;
        res.isPasteOp = false;
        return res;
    }
    if (rhs.kind == PPTokenKind::Placemarker)
    {
        PPToken res = lhs;
        res.isPasteOp = false;
        return res;
    }

    const std::string combined = lhs.text + rhs.text;
    auto lexed = tokenize(combined, loc.fileName(), loc.line, /*suppressErrors=*/true);
    std::vector<PPToken> real;
    for (auto &t : lexed)
        if (t.kind != PPTokenKind::Newline && t.kind != PPTokenKind::Eof)
            real.push_back(std::move(t));

    if (real.size() != 1)
    {
        error(loc.line, loc.col,
              "pasting '" + lhs.text + "' and '" + rhs.text +
                  "' does not give a valid preprocessing token",
              loc.fileName());
        PPToken fallback = lhs;
        fallback.text = combined;
        fallback.isPasteOp = false;
        return fallback;
    }

    PPToken result = std::move(real[0]);
    result.file = loc.file;
    result.line = loc.line;
    result.col = loc.col;
    result.leadingSpace = lhs.leadingSpace;
    result.atBOL = lhs.atBOL;
    result.isPasteOp = false;
    result.hideSet = hideSetIntersect(lhs.hideSet, rhs.hideSet);
    return result;
}

std::vector<PPToken> Preprocessor::applyTokenPasting(const std::vector<PPToken> &tokens,
                                                     const PPToken &loc)
{
    std::vector<PPToken> out;
    out.reserve(tokens.size());

    size_t i = 0;
    while (i < tokens.size())
    {
        // Only paste tokens explicitly marked as '##' operators in the macro
        // definition; '##' tokens arriving from arguments or prior pastes must
        // remain ordinary punctuators (C99 §6.10.3.3).
        if (tokens[i].isPasteOp)
        {
            if (out.empty() || i + 1 >= tokens.size())
            {
                error(loc.line, loc.col, "'##' cannot appear at either end of a macro expansion",
                      loc.fileName());
                ++i;
                continue;
            }
            const PPToken lhs = std::move(out.back());
            out.pop_back();
            const PPToken &rhs = tokens[i + 1];
            out.push_back(pastePair(lhs, rhs, loc));
            i += 2;
            continue;
        }
        out.push_back(tokens[i]);
        ++i;
    }

    // Strip any remaining internal placemarkers after pasting completes.
    std::vector<PPToken> cleaned;
    cleaned.reserve(out.size());
    for (auto &t : out)
    {
        if (t.kind != PPTokenKind::Placemarker)
            cleaned.push_back(std::move(t));
    }
    return cleaned;
}

std::vector<PPToken> Preprocessor::substituteArgs(const MacroDef &macro,
                                                  const std::vector<std::vector<PPToken>> &args,
                                                  const PPToken &callSite, bool inIfExpr)
{
    const auto &body = macro.body;
    std::vector<PPToken> out;
    out.reserve(body.size());

    // Cache pre-expanded arguments lazily so each argument is expanded at most
    // once per macro invocation (e.g. TWICE(__COUNTER__) -> 0 0).
    std::vector<std::optional<std::vector<PPToken>>> expandedCache(args.size());
    auto getExpandedArg = [&](size_t idx) -> const std::vector<PPToken> &
    {
        if (!expandedCache[idx].has_value())
            expandedCache[idx] = expandTokens(args[idx], /*allowMultilineArgs=*/true, inIfExpr);
        return *expandedCache[idx];
    };

    auto makePlacemarker = [&](bool leadingSpace)
    {
        PPToken pm;
        pm.kind = PPTokenKind::Placemarker;
        pm.file = callSite.file;
        pm.line = callSite.line;
        pm.col = callSite.col;
        pm.leadingSpace = leadingSpace;
        return pm;
    };

    auto checkTokenBudget = [&](size_t addCount) -> bool
    {
        if (addCount > kMaxExpansionTokens ||
            expansionTokensProduced_ > kMaxExpansionTokens - addCount)
        {
            error(callSite.line, callSite.col, "macro expansion token limit exceeded",
                  callSite.fileName());
            fatalAborted_ = true;
            return false;
        }
        expansionTokensProduced_ += addCount;
        return true;
    };

    for (size_t i = 0; i < body.size(); ++i)
    {
        if (fatalAborted_)
            return {};

        const PPToken &t = body[i];

        // Stringification: `# param` inside a function-like macro.
        if (macro.isFunctionLike && t.isPunct("#") && i + 1 < body.size() &&
            body[i + 1].kind == PPTokenKind::Ident)
        {
            const int pidx = findParamIndex(macro, body[i + 1].text);
            if (pidx >= 0)
            {
                if (!checkTokenBudget(1))
                    return {};
                PPToken strTok = stringify(args[static_cast<size_t>(pidx)], callSite);
                strTok.leadingSpace = t.leadingSpace;
                out.push_back(std::move(strTok));
                ++i;
                continue;
            }
            error(callSite.line, callSite.col, "'#' is not followed by a macro parameter",
                  callSite.fileName());
            continue;
        }

        // GNU extension: `, ## __VA_ARGS__` (and `, ## args` for named variadics)
        // elides the comma when the variadic argument is empty.
        if (macro.isVariadic && macro.variadicParam && t.isPunct(",") && i + 2 < body.size() &&
            body[i + 1].isPasteOp && body[i + 2].kind == PPTokenKind::Ident &&
            body[i + 2].text == *macro.variadicParam)
        {
            const size_t vaIdx = macro.params.size();
            const auto &vaArg = args[vaIdx];
            if (vaArg.empty())
            {
                i += 2; // drop ',', '##', and empty variadic arg
                continue;
            }
            const auto &expandedVa = getExpandedArg(vaIdx);
            if (fatalAborted_ || !checkTokenBudget(1 + expandedVa.size()))
                return {};
            out.push_back(t);
            if (!expandedVa.empty())
            {
                const size_t startIdx = out.size();
                for (const auto &et : expandedVa)
                    out.push_back(et);
                out[startIdx].leadingSpace = body[i + 2].leadingSpace;
            }
            i += 2;
            continue;
        }

        // Parameter substitution.
        if (macro.isFunctionLike && t.kind == PPTokenKind::Ident)
        {
            const int pidx = findParamIndex(macro, t.text);
            if (pidx >= 0)
            {
                const size_t uidx = static_cast<size_t>(pidx);
                const auto &rawArg = args[uidx];
                const bool prevPaste = !out.empty() && out.back().isPasteOp;
                const bool nextPaste = (i + 1 < body.size()) && body[i + 1].isPasteOp;

                if (prevPaste || nextPaste)
                {
                    // Operands of ## are substituted WITHOUT pre-expansion;
                    // empty arguments become a Placemarker token.
                    if (rawArg.empty())
                    {
                        if (!checkTokenBudget(1))
                            return {};
                        out.push_back(makePlacemarker(t.leadingSpace));
                    }
                    else
                    {
                        if (!checkTokenBudget(rawArg.size()))
                            return {};
                        const size_t startIdx = out.size();
                        for (const auto &at : rawArg)
                            out.push_back(at);
                        out[startIdx].leadingSpace = t.leadingSpace;
                    }
                }
                else
                {
                    // Normal parameter: use lazily pre-expanded argument.
                    const auto &expanded = getExpandedArg(uidx);
                    if (fatalAborted_)
                        return {};
                    if (!expanded.empty())
                    {
                        if (!checkTokenBudget(expanded.size()))
                            return {};
                        const size_t startIdx = out.size();
                        for (const auto &et : expanded)
                            out.push_back(et);
                        out[startIdx].leadingSpace = t.leadingSpace;
                    }
                }
                continue;
            }
        }

        if (!checkTokenBudget(1))
            return {};
        out.push_back(t);
    }

    return applyTokenPasting(out, callSite);
}

void Preprocessor::expandInto(std::deque<PPToken> &queue, std::vector<PPToken> &out,
                              bool allowMultilineArgs, bool inIfExpr, const RefillFn &refill)
{
    // At top-level (expandDepth_ == 0 and not inside a nested #include
    // triggered by macro argument refill), track the frontier of unexpanded
    // source tokens at the back of `queue` so expansion step and token budgets
    // apply per top-level macro invocation rather than capping total file size.
    const bool isTopLevel = (expandDepth_ == 0 && !inMacroArgRefill_);
    size_t frontierSize = queue.size();

    auto applyHideSet =
        [](std::vector<PPToken> &replaced, const HideSet &newHS, const PPToken &callSite)
    {
        HideSet lastIn = nullptr;
        HideSet lastOut = newHS;
        for (auto &rt : replaced)
        {
            if (rt.hideSet != lastIn)
            {
                lastIn = rt.hideSet;
                lastOut = hideSetUnion(lastIn, newHS);
            }
            rt.hideSet = lastOut;
            rt.file = callSite.file;
            rt.line = callSite.line;
            rt.col = callSite.col;
            rt.isPasteOp = false;
        }
    };

    while (!queue.empty())
    {
        if (fatalAborted_)
            return;

        if (isTopLevel && queue.size() <= frontierSize)
        {
            expansionSteps_ = 0;
            expansionTokensProduced_ = 0;
            frontierSize = queue.size() - 1;
        }

        PPToken tok = std::move(queue.front());
        queue.pop_front();

        // Inside #if/#elif expressions, resolve `defined X` and `defined(X)`
        // directly (whether written literally or produced by a macro) without
        // expanding the queried identifier.
        if (inIfExpr && tok.isIdent("defined"))
        {
            bool hasParen = false;
            if (!queue.empty() && queue.front().isPunct("("))
            {
                hasParen = true;
                queue.pop_front();
            }
            if (queue.empty() || queue.front().kind != PPTokenKind::Ident)
            {
                error(tok.line, tok.col, "expected macro name after 'defined'", tok.fileName());
                return;
            }
            const std::string targetName = queue.front().text;
            queue.pop_front();
            if (hasParen)
            {
                if (queue.empty() || !queue.front().isPunct(")"))
                {
                    error(tok.line, tok.col, "expected ')' after 'defined(...'", tok.fileName());
                    return;
                }
                queue.pop_front();
            }
            const bool isDef = macros_.find(targetName) != macros_.end();
            PPToken num;
            num.kind = PPTokenKind::Number;
            num.text = isDef ? "1" : "0";
            num.file = tok.file;
            num.line = tok.line;
            num.col = tok.col;
            num.leadingSpace = tok.leadingSpace;
            num.atBOL = tok.atBOL;
            out.push_back(std::move(num));
            continue;
        }

        if (tok.kind != PPTokenKind::Ident)
        {
            out.push_back(std::move(tok));
            continue;
        }

        auto it = macros_.find(tok.text);
        if (it == macros_.end() || hideSetContains(tok.hideSet, tok.text))
        {
            out.push_back(std::move(tok));
            continue;
        }

        // Hold a shared_ptr to the immutable MacroDef so directives processed
        // during macro-argument refill (#undef/#define/#pragma pop_macro) can
        // never invalidate or mutate this in-flight macro invocation.
        const std::shared_ptr<const MacroDef> macroPtr = it->second;
        const MacroDef &macro = *macroPtr;

        if (++expansionSteps_ > kMaxExpansionSteps)
        {
            error(tok.line, tok.col, "macro expansion limit exceeded", tok.fileName());
            fatalAborted_ = true;
            return;
        }

        // Dynamic builtin macros (__LINE__, __FILE__, __COUNTER__).
        if (macro.isBuiltin)
        {
            PPToken rep;
            rep.file = tok.file;
            rep.line = tok.line;
            rep.col = tok.col;
            rep.leadingSpace = tok.leadingSpace;
            rep.atBOL = tok.atBOL;
            if (macro.name == "__LINE__")
            {
                rep.kind = PPTokenKind::Number;
                rep.text = std::to_string(tok.line);
            }
            else if (macro.name == "__FILE__")
            {
                rep.kind = PPTokenKind::StringLit;
                rep.text = "\"" + escapeForStringLiteral(tok.fileName()) + "\"";
            }
            else if (macro.name == "__COUNTER__")
            {
                rep.kind = PPTokenKind::Number;
                rep.text = std::to_string(counter_++);
            }
            out.push_back(std::move(rep));
            continue;
        }

        // Object-like macro.
        if (!macro.isFunctionLike)
        {
            auto replaced = applyTokenPasting(macro.body, tok);
            if (replaced.size() > kMaxExpansionTokens ||
                expansionTokensProduced_ > kMaxExpansionTokens - replaced.size())
            {
                error(tok.line, tok.col, "macro expansion token limit exceeded", tok.fileName());
                fatalAborted_ = true;
                return;
            }
            expansionTokensProduced_ += replaced.size();
            const HideSet newHS = hideSetAdd(tok.hideSet, macro.name);
            applyHideSet(replaced, newHS, tok);
            if (!replaced.empty())
            {
                replaced.front().leadingSpace = tok.leadingSpace;
                replaced.front().atBOL = tok.atBOL;
            }
            for (auto rit = replaced.rbegin(); rit != replaced.rend(); ++rit)
                queue.push_front(std::move(*rit));
            continue;
        }

        // Function-like macro: check whether '(' follows (optionally across newlines).
        std::vector<PPToken> skippedNewlines;
        if (allowMultilineArgs)
        {
            while (!queue.empty() && queue.front().kind == PPTokenKind::Newline)
            {
                skippedNewlines.push_back(std::move(queue.front()));
                queue.pop_front();
            }
        }

        if (queue.empty() || !queue.front().isPunct("("))
        {
            // Not an invocation: restore any skipped newlines and emit identifier verbatim.
            for (auto rit = skippedNewlines.rbegin(); rit != skippedNewlines.rend(); ++rit)
                queue.push_front(std::move(*rit));
            out.push_back(std::move(tok));
            continue;
        }

        // Consume '(' and collect comma-separated balanced-paren arguments.
        queue.pop_front(); // consume '('
        std::vector<std::vector<PPToken>> rawArgs;
        std::vector<PPToken> curArg;
        int parenDepth = 0;
        bool sawClose = false;
        PPToken closeParen;

        while (!sawClose)
        {
            if (queue.empty())
            {
                if (refill)
                {
                    const size_t before = queue.size();
                    if (refill(queue))
                    {
                        if (isTopLevel)
                            frontierSize += (queue.size() - before);
                        continue;
                    }
                }
                break;
            }

            PPToken t = std::move(queue.front());
            queue.pop_front();

            if (t.isPunct("("))
            {
                ++parenDepth;
                curArg.push_back(std::move(t));
            }
            else if (t.isPunct(")"))
            {
                if (parenDepth == 0)
                {
                    closeParen = std::move(t);
                    sawClose = true;
                    break;
                }
                --parenDepth;
                curArg.push_back(std::move(t));
            }
            else if (t.isPunct(",") && parenDepth == 0)
            {
                // For variadic macros, once we have collected all fixed params,
                // keep commas inside the variadic argument.
                if (macro.isVariadic && rawArgs.size() == macro.params.size())
                {
                    curArg.push_back(std::move(t));
                }
                else
                {
                    rawArgs.push_back(cleanArgTokens(curArg));
                    curArg.clear();
                }
            }
            else
            {
                curArg.push_back(std::move(t));
            }
        }

        if (fatalAborted_)
            return;

        if (!sawClose)
        {
            error(tok.line, tok.col, "unterminated invocation of macro '" + macro.name + "'",
                  tok.fileName());
            return;
        }

        // Advance top-level frontier past original source tokens consumed as
        // arguments of this invocation.
        if (isTopLevel && queue.size() < frontierSize)
            frontierSize = queue.size();

        // Distinguish `F()` (0 args for 0-param macro) vs `G()` (1 empty arg).
        auto cleanedLast = cleanArgTokens(curArg);
        if (rawArgs.empty() && cleanedLast.empty() && macro.params.empty() && !macro.isVariadic)
        {
            // 0 arguments.
        }
        else
        {
            rawArgs.push_back(std::move(cleanedLast));
        }

        // Validate argument count.
        if (macro.isVariadic)
        {
            if (rawArgs.size() < macro.params.size())
            {
                error(tok.line, tok.col, "too few arguments to variadic macro '" + macro.name + "'",
                      tok.fileName());
                continue;
            }
            if (rawArgs.size() == macro.params.size())
                rawArgs.emplace_back(); // empty variadic argument
        }
        else if (rawArgs.size() != macro.params.size())
        {
            error(tok.line, tok.col,
                  "macro '" + macro.name + "' expects " + std::to_string(macro.params.size()) +
                      " argument(s), got " + std::to_string(rawArgs.size()),
                  tok.fileName());
            continue;
        }

        // Substitute parameters, handle # and ##, apply Prosser hide-set intersection.
        auto replaced = substituteArgs(macro, rawArgs, tok, inIfExpr);
        if (fatalAborted_)
            return;
        const HideSet newHS =
            hideSetAdd(hideSetIntersect(tok.hideSet, closeParen.hideSet), macro.name);
        applyHideSet(replaced, newHS, tok);
        if (!replaced.empty())
        {
            replaced.front().leadingSpace = tok.leadingSpace;
            replaced.front().atBOL = tok.atBOL;
        }

        // Preserve any skipped newlines that preceded '(' after the expansion so
        // physical line numbers stay aligned.
        for (auto rit = skippedNewlines.rbegin(); rit != skippedNewlines.rend(); ++rit)
            queue.push_front(std::move(*rit));
        if (isTopLevel)
            frontierSize += skippedNewlines.size();
        for (auto rit = replaced.rbegin(); rit != replaced.rend(); ++rit)
            queue.push_front(std::move(*rit));
    }
}

std::vector<PPToken> Preprocessor::expandTokens(const std::vector<PPToken> &input,
                                                bool allowMultilineArgs, bool inIfExpr)
{
    if (fatalAborted_)
        return {};
    DepthGuard guard(expandDepth_);
    if (expandDepth_ > kMaxExpandDepth)
    {
        const int64_t line = input.empty() ? 1 : input.front().line;
        const int col = input.empty() ? 1 : input.front().col;
        const std::string &file = input.empty() ? std::string{} : input.front().fileName();
        error(line, col, "macro expansion nesting too deep", file);
        fatalAborted_ = true;
        return {};
    }

    std::deque<PPToken> queue(input.begin(), input.end());
    std::vector<PPToken> out;
    out.reserve(input.size());
    expandInto(queue, out, allowMultilineArgs, inIfExpr);
    return out;
}

} // namespace cc::pp
