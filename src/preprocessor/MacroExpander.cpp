#include "preprocessor/Preprocessor.h"

#include <algorithm>
#include <unordered_set>

namespace cc::pp
{
namespace
{

std::unordered_set<std::string> intersectHideSets(const std::unordered_set<std::string> &a,
                                                  const std::unordered_set<std::string> &b)
{
    std::unordered_set<std::string> out;
    for (const auto &s : a)
        if (b.find(s) != b.end())
            out.insert(s);
    return out;
}

std::string escapeForStringLiteral(const std::string &raw)
{
    std::string out;
    out.reserve(raw.size() + 4);
    for (char c : raw)
    {
        if (c == '\\' || c == '"')
            out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

int findParamIndex(const MacroDef &macro, const std::string &name)
{
    if (macro.isVariadic && name == "__VA_ARGS__")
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
        if (out.empty())
            copy.leadingSpace = false;
        else if (pendingSpace)
            copy.leadingSpace = true;
        pendingSpace = false;
        out.push_back(std::move(copy));
    }
    return out;
}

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
        return rhs;
    if (rhs.kind == PPTokenKind::Placemarker)
        return lhs;

    const std::string combined = lhs.text + rhs.text;
    auto lexed = tokenize(combined, loc.file, loc.line);
    // Filter out any trailing newline/eof (none expected from a single paste).
    std::vector<PPToken> real;
    for (auto &t : lexed)
        if (t.kind != PPTokenKind::Newline && t.kind != PPTokenKind::Eof)
            real.push_back(std::move(t));

    if (real.size() != 1)
    {
        error(loc.line, loc.col,
              "pasting '" + lhs.text + "' and '" + rhs.text +
                  "' does not give a valid preprocessing token");
        PPToken fallback = lhs;
        fallback.text = combined;
        return fallback;
    }

    PPToken result = std::move(real[0]);
    result.file = loc.file;
    result.line = loc.line;
    result.col = loc.col;
    result.leadingSpace = lhs.leadingSpace;
    result.atBOL = lhs.atBOL;
    result.hideSet = intersectHideSets(lhs.hideSet, rhs.hideSet);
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
        if (tokens[i].isPunct("##"))
        {
            if (out.empty() || i + 1 >= tokens.size())
            {
                error(loc.line, loc.col, "'##' cannot appear at either end of a macro expansion");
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
                                                  const PPToken &callSite)
{
    const auto &body = macro.body;
    std::vector<PPToken> out;
    out.reserve(body.size());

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

    for (size_t i = 0; i < body.size(); ++i)
    {
        const PPToken &t = body[i];

        // Stringification: `# param` inside a function-like macro.
        if (macro.isFunctionLike && t.isPunct("#") && i + 1 < body.size() &&
            body[i + 1].kind == PPTokenKind::Ident)
        {
            const int pidx = findParamIndex(macro, body[i + 1].text);
            if (pidx >= 0)
            {
                PPToken strTok = stringify(args[static_cast<size_t>(pidx)], callSite);
                strTok.leadingSpace = t.leadingSpace;
                out.push_back(std::move(strTok));
                ++i;
                continue;
            }
            error(callSite.line, callSite.col, "'#' is not followed by a macro parameter");
            continue;
        }

        // GNU extension: `, ## __VA_ARGS__` elides the comma when __VA_ARGS__ is empty.
        if (macro.isVariadic && t.isPunct(",") && i + 2 < body.size() &&
            body[i + 1].isPunct("##") && body[i + 2].isIdent("__VA_ARGS__"))
        {
            const auto &vaArg = args[macro.params.size()];
            if (vaArg.empty())
            {
                i += 2; // drop ',', '##', and empty __VA_ARGS__
                continue;
            }
            // Non-empty __VA_ARGS__: keep the comma, drop '##', and let normal
            // expansion of __VA_ARGS__ happen next.
            out.push_back(t);
            auto expandedVa = expandTokens(vaArg, /*allowMultilineArgs=*/true);
            if (!expandedVa.empty())
                expandedVa.front().leadingSpace = body[i + 2].leadingSpace;
            for (auto &et : expandedVa)
                out.push_back(std::move(et));
            i += 2;
            continue;
        }

        // Parameter substitution.
        if (macro.isFunctionLike && t.kind == PPTokenKind::Ident)
        {
            const int pidx = findParamIndex(macro, t.text);
            if (pidx >= 0)
            {
                const auto &rawArg = args[static_cast<size_t>(pidx)];
                const bool prevPaste = !out.empty() && out.back().isPunct("##");
                const bool nextPaste = (i + 1 < body.size()) && body[i + 1].isPunct("##");

                if (prevPaste || nextPaste)
                {
                    // Operands of ## are substituted WITHOUT pre-expansion;
                    // empty arguments become a Placemarker token.
                    if (rawArg.empty())
                    {
                        out.push_back(makePlacemarker(t.leadingSpace));
                    }
                    else
                    {
                        const size_t startIdx = out.size();
                        for (const auto &at : rawArg)
                            out.push_back(at);
                        out[startIdx].leadingSpace = t.leadingSpace;
                    }
                }
                else
                {
                    // Normal parameter: fully expand the argument before substituting.
                    auto expanded = expandTokens(rawArg, /*allowMultilineArgs=*/true);
                    if (!expanded.empty())
                    {
                        expanded.front().leadingSpace = t.leadingSpace;
                        for (auto &et : expanded)
                            out.push_back(std::move(et));
                    }
                }
                continue;
            }
        }

        out.push_back(t);
    }

    return applyTokenPasting(out, callSite);
}

void Preprocessor::expandInto(std::deque<PPToken> &queue, std::vector<PPToken> &out,
                              bool allowMultilineArgs)
{
    while (!queue.empty())
    {
        PPToken tok = std::move(queue.front());
        queue.pop_front();

        if (tok.kind != PPTokenKind::Ident)
        {
            out.push_back(std::move(tok));
            continue;
        }

        auto it = macros_.find(tok.text);
        if (it == macros_.end() || tok.hideSet.find(tok.text) != tok.hideSet.end())
        {
            out.push_back(std::move(tok));
            continue;
        }

        const MacroDef macro = it->second; // copy in case expansion inspects macros_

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
                rep.text = "\"" + escapeForStringLiteral(tok.file) + "\"";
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
            auto newHS = tok.hideSet;
            newHS.insert(macro.name);
            for (auto &rt : replaced)
            {
                rt.hideSet.insert(newHS.begin(), newHS.end());
                rt.file = tok.file;
                rt.line = tok.line;
                rt.col = tok.col;
            }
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

        while (!queue.empty())
        {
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
                // keep commas inside __VA_ARGS__.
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

        if (!sawClose)
        {
            error(tok.line, tok.col, "unterminated invocation of macro '" + macro.name + "'");
            return;
        }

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
                error(tok.line, tok.col,
                      "too few arguments to variadic macro '" + macro.name + "'");
                continue;
            }
            if (rawArgs.size() == macro.params.size())
                rawArgs.emplace_back(); // empty __VA_ARGS__
        }
        else if (rawArgs.size() != macro.params.size())
        {
            error(tok.line, tok.col,
                  "macro '" + macro.name + "' expects " + std::to_string(macro.params.size()) +
                      " argument(s), got " + std::to_string(rawArgs.size()));
            continue;
        }

        // Substitute parameters, handle # and ##, apply Prosser hide-set intersection.
        auto replaced = substituteArgs(macro, rawArgs, tok);
        auto newHS = intersectHideSets(tok.hideSet, closeParen.hideSet);
        newHS.insert(macro.name);
        for (auto &rt : replaced)
        {
            rt.hideSet.insert(newHS.begin(), newHS.end());
            rt.file = tok.file;
            rt.line = tok.line;
            rt.col = tok.col;
        }
        if (!replaced.empty())
        {
            replaced.front().leadingSpace = tok.leadingSpace;
            replaced.front().atBOL = tok.atBOL;
        }

        // Preserve any skipped newlines that preceded '(' after the expansion so
        // physical line numbers stay aligned.
        for (auto rit = skippedNewlines.rbegin(); rit != skippedNewlines.rend(); ++rit)
            queue.push_front(std::move(*rit));
        for (auto rit = replaced.rbegin(); rit != replaced.rend(); ++rit)
            queue.push_front(std::move(*rit));
    }
}

std::vector<PPToken> Preprocessor::expandTokens(const std::vector<PPToken> &input,
                                                bool allowMultilineArgs)
{
    std::deque<PPToken> queue(input.begin(), input.end());
    std::vector<PPToken> out;
    out.reserve(input.size());
    expandInto(queue, out, allowMultilineArgs);
    return out;
}

} // namespace cc::pp
