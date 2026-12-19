#include "diagnostic.h"

namespace cc::diag
{

// Returns the 1-based Nth line of `src` (splits on '\n', stripping trailing '\r').
// Returns an empty string if n is out of range.
std::string DiagnosticEngine::getLineFromSource(const std::string &src, int n)
{
    if (n < 1)
        return {};
    int current = 1;
    std::size_t start = 0;
    while (start <= src.size())
    {
        std::size_t end = src.find('\n', start);
        if (end == std::string::npos)
            end = src.size();
        if (current == n)
        {
            std::size_t len = end - start;
            if (len > 0 && src[start + len - 1] == '\r')
                --len;
            return src.substr(start, len);
        }
        ++current;
        start = end + 1;
    }
    return {};
}

void DiagnosticEngine::registerSource(const std::string &file, const std::string &src)
{
    if (!file.empty())
        fileSources.try_emplace(file, src);
}

void DiagnosticEngine::report(DiagLevel level, Location loc, std::string msg, Severity severity)
{
    Diagnostic d{level, std::move(loc), std::move(msg), severity};
    diagnostics.push_back(d);
    if (severity == Severity::Warning)
        warnings.push_back(std::move(d));
    else
        errors.push_back(std::move(d));
}

void DiagnosticEngine::warn(DiagLevel level, Location loc, std::string msg)
{
    report(level, std::move(loc), std::move(msg), Severity::Warning);
}

bool DiagnosticEngine::hasErrors() const { return !errors.empty(); }

bool DiagnosticEngine::hasWarnings() const { return !warnings.empty(); }

void DiagnosticEngine::print(std::ostream &os) const
{
    const std::string defaultFile = filename.empty() ? std::string("<input>") : filename;
    for (const auto &e : diagnostics)
    {
        const std::string &srcFile = e.location.file.empty() ? defaultFile : e.location.file;
        const char *sevLabel = (e.severity == Severity::Warning) ? "warning" : "error";
        os << srcFile << ':' << e.location.line << ':' << e.location.column << ": " << sevLabel
           << ": " << e.message << '\n';

        const std::string *srcText = nullptr;
        if (!e.location.file.empty())
        {
            auto it = fileSources.find(e.location.file);
            if (it != fileSources.end())
                srcText = &it->second;
            else if (e.location.file == filename && !source.empty())
                srcText = &source;
        }
        else if (!source.empty())
        {
            srcText = &source;
        }

        if (srcText == nullptr || srcText->empty())
            continue;

        // Count total lines to detect out-of-range line numbers.
        // A source ending without a trailing newline still has at least one line.
        int totalLines = 1;
        for (char c : *srcText)
            if (c == '\n')
                ++totalLines;
        // Subtract one if source ends with '\n' (that trailing newline adds a phantom line).
        if (!srcText->empty() && srcText->back() == '\n')
            --totalLines;

        if (e.location.line < 1 || e.location.line > totalLines)
            continue;

        const std::string raw = getLineFromSource(*srcText, e.location.line);

        // Expand tabs to TAB_WIDTH spaces for display.
        std::string expanded;
        expanded.reserve(raw.size());
        for (char c : raw)
        {
            if (c == '\t')
                expanded.append(TAB_WIDTH, ' ');
            else
                expanded += c;
        }

        // Clamp column: col < 1 -> 1; col - 1 > expanded length -> past end.
        int col = e.location.column;
        if (col < 1)
            col = 1;
        int caretPos = col - 1;
        if (caretPos > static_cast<int>(expanded.size()))
            caretPos = static_cast<int>(expanded.size());

        const std::string gutter(4, ' ');
        os << gutter << expanded << '\n';
        os << gutter << std::string(static_cast<size_t>(caretPos), ' ') << '^' << '\n';
    }
}

} // namespace cc::diag
