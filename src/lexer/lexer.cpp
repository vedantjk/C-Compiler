#include "lexer.h"

#include <charconv>
#include <limits>

namespace cc::lexer
{
using namespace cc::diag;

std::unordered_map<std::string, TokenType> Lexer::keywords{
    {"auto", AUTO},         {"break", BREAK},       {"case", CASE},         {"char", CHAR},
    {"const", CONST},       {"continue", CONTINUE}, {"default", DEFAULT},   {"do", DO},
    {"double", DOUBLE},     {"else", ELSE},         {"enum", ENUM},         {"extern", EXTERN},
    {"float", FLOAT},       {"for", FOR},           {"goto", GOTO},         {"if", IF},
    {"int", INT},           {"long", LONG},         {"register", REGISTER}, {"return", RETURN},
    {"short", SHORT},       {"signed", SIGNED},     {"sizeof", SIZEOF},     {"static", STATIC},
    {"struct", STRUCT},     {"switch", SWITCH},     {"typedef", TYPEDEF},   {"union", UNION},
    {"unsigned", UNSIGNED}, {"void", VOID},         {"volatile", VOLATILE}, {"while", WHILE},
};

// ============================================================
// Utility helpers — cursor advance, peek, match, error reporting
// ============================================================
std::shared_ptr<const std::string> Lexer::internFile(const std::string &name)
{
    auto it = fileInternPool.find(name);
    if (it != fileInternPool.end())
        return it->second;
    auto ptr = std::make_shared<const std::string>(name);
    fileInternPool.emplace(name, ptr);
    return ptr;
}

void Lexer::addToken(TokenType token)
{
    std::string lexeme = input.substr(start, current - start);
    if (token == EOF_TOKEN)
        lexeme = "";
    else
        atBOL = false;
    tokens.push_back({token, std::move(lexeme), line, col, currentFile});
}

bool Lexer::isAtEnd() const { return current >= (int)input.size(); }

char Lexer::advance()
{
    char c = input[current++];
    if (c == '\n')
    {
        if (line < std::numeric_limits<int>::max())
            line++;
        col = 1;
        atBOL = true;
    }
    else if (c == '\t')
    {
        col += diag::TAB_WIDTH;
    }
    else
        col++;
    return c;
}

void Lexer::error(int line, int col, std::string error_message)
{
    diag::DiagLevel diagLevel{diag::DiagLevel::LEXER};
    diag::Location location{line, col, currentFile ? *currentFile : std::string{}};
    diagnosticEngine.report(diagLevel, location, error_message);
}

bool Lexer::match(char expected)
{
    if (isAtEnd())
        return false;
    if (input[current] != expected)
        return false;

    current++;
    return true;
}

char Lexer::peek() const
{
    if (isAtEnd())
        return '\0';
    return input[current];
}

char Lexer::peekNext() const
{
    if (current + 1 >= (int)input.size())
        return '\0';
    return input[current + 1];
}

bool Lexer::isValidEscape(char c)
{
    // C89 simple escapes plus octal-digit start and hex prefix.
    switch (c)
    {
    case 'n':
    case 't':
    case 'r':
    case '\\':
    case '\'':
    case '"':
    case 'a':
    case 'b':
    case 'f':
    case 'v':
    case '?':
    case '0':
    case '1':
    case '2':
    case '3':
    case '4':
    case '5':
    case '6':
    case '7':
    case 'x':
    case 'X':
        return true;
    default:
        return false;
    }
}

// ============================================================
// Token scanners — invoked once the leading char(s) identify the token kind
// ============================================================
void Lexer::string()
{
    while (peek() != '"' && !isAtEnd())
    {
        if (peek() == '\n')
        {
            error(line, col, "newline in string literal");
            return;
        }
        if (peek() == '\\')
        {
            advance();
            if (isAtEnd())
                break;
            if (!isValidEscape(peek()))
            {
                error(line, col, "invalid escape sequence in string literal");
            }
            advance();
        }
        else
        {
            advance();
        }
    }

    if (isAtEnd())
    {
        error(line, col, "Unterminated string");
        return;
    }

    advance();
    addToken(STRING_LITERAL);
}

void Lexer::number()
{
    // A leading dot (dispatched from the '.' case when followed by a digit) is
    // always a float, e.g. .5 or .01e+2. The integer digits, if any, are already
    // consumed by the caller; here input[start] is the dot.
    bool isFloat = (input[start] == '.');

    // Hex integer (cannot start with '.').
    if (!isFloat && input[start] == '0' && (peek() == 'x' || peek() == 'X'))
    {
        advance(); // consume x/X
        if (!std::isxdigit(peek()))
        {
            error(line, col, "Hex constant requires at least one digit");
            return;
        }
        while (std::isxdigit(peek()))
            advance();
        consumeIntSuffix();
        if (continuesNumber())
        {
            rejectBadNumber();
            return;
        }
        addToken(CONSTANT);
        return;
    }

    while (std::isdigit(peek()))
        advance();

    // At most one dot: a second '.' (1.0e10.0, .5.5) is caught by the boundary
    // check below as part of an invalid preprocessing number.
    if (!isFloat && peek() == '.')
    {
        isFloat = true;
        advance();
        while (std::isdigit(peek()))
            advance();
    }

    if (peek() == 'e' || peek() == 'E')
    {
        isFloat = true;
        advance();
        if (peek() == '+' || peek() == '-')
            advance();
        if (!std::isdigit(peek()))
        {
            error(line, col, "Exponent requires at least one digit");
            return;
        }
        while (std::isdigit(peek()))
            advance();
    }

    if (isFloat)
        consumeFloatSuffix();
    else
        consumeIntSuffix();

    // A constant must end at a non-(pp-number) character. A trailing letter, '_',
    // or '.' means the whole run is a preprocessing number that can't convert to a
    // constant (1E2x, 2._, 1.0e10.0, 1.e-10x, 123abc).
    if (continuesNumber())
    {
        rejectBadNumber();
        return;
    }

    addToken(isFloat ? FLOATING_CONSTANT : CONSTANT);
}

bool Lexer::continuesNumber()
{
    char c = peek();
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.';
}

void Lexer::rejectBadNumber()
{
    error(line, col, "invalid numeric constant");
    while (continuesNumber()) // absorb the junk so it doesn't leak out as more tokens
        advance();
}

void Lexer::consumeFloatSuffix()
{
    if (peek() == 'f' || peek() == 'F' || peek() == 'l' || peek() == 'L')
        advance();
}

void Lexer::consumeIntSuffix()
{
    // C89 IS: (u|U)(l|L)?|(l|L)(u|U)?
    if (peek() == 'u' || peek() == 'U')
    {
        advance();
        if (peek() == 'l' || peek() == 'L')
            advance();
    }
    else if (peek() == 'l' || peek() == 'L')
    {
        advance();
        if (peek() == 'u' || peek() == 'U')
            advance();
    }

    // A valid suffix is maximal, so any suffix letter still remaining here is
    // a duplicated/invalid suffix (42uu, 42ll, 42ull, ...). Report it once and
    // absorb the rest, otherwise the leftover letters leak out as an identifier.
    if (peek() == 'u' || peek() == 'U' || peek() == 'l' || peek() == 'L')
    {
        error(line, col, "invalid integer constant suffix");
        while (peek() == 'u' || peek() == 'U' || peek() == 'l' || peek() == 'L')
            advance();
    }
}

void Lexer::identifier()
{
    while (std::isalnum(peek()) || peek() == '_')
        advance();

    std::string text = input.substr(start, current - start);
    TokenType type;
    auto it = keywords.find(text);
    if (it == keywords.end())
        type = IDENTIFIER;
    else
        type = it->second;
    addToken(type);
}

void Lexer::Char()
{
    if (isAtEnd())
    {
        error(line, col, "Unterminated character constant");
        return;
    }

    // Empty character constant ''
    if (peek() == '\'')
    {
        advance(); // consume closing quote
        error(line, col, "Empty character constant");
        return;
    }

    if (peek() == '\\')
    {
        advance(); // consume backslash
        if (isAtEnd())
        {
            error(line, col, "Unterminated character constant");
            return;
        }
        if (!isValidEscape(peek()))
        {
            error(line, col, "invalid escape sequence in character constant");
        }
        advance(); // consume escape char (even if invalid, for recovery)
    }
    else
    {
        advance(); // consume the character
    }

    if (isAtEnd() || peek() != '\'')
    {
        error(line, col, "Unterminated or malformed character constant");
        // advance to closing quote or EOF for error recovery
        while (!isAtEnd() && peek() != '\'')
            advance();
        if (!isAtEnd())
            advance();
        return;
    }

    advance(); // consume closing quote
    addToken(CONSTANT);
}

void Lexer::comment()
{
    advance();
    while (!isAtEnd() && !(peek() == '*' && peekNext() == '/'))
    {
        advance();
    }

    if (isAtEnd())
    {
        error(line, col, "Unterminated block comment");
        return;
    }

    advance();
    advance();
}

// ============================================================
// Main dispatch — branches on the next char to pick a scanner
// ============================================================
void Lexer::scanToken()
{
    const int tokCol = col;
    const bool hashAtCol1 = (col == 1 && atBOL);
    char c = advance();
    switch (c)
    {
    case '[':
        addToken(LEFT_BRACKET);
        break;
    case ']':
        addToken(RIGHT_BRACKET);
        break;
    case '~':
        addToken(TILDE);
        break;
    case '&':
        if (match('&'))
        {
            addToken(AND_OP);
        }
        else if (match('='))
        {
            addToken(AND_ASSIGN);
        }
        else
        {
            addToken(AMPERSAND);
        }
        break;
    case '|':
        if (match('='))
            addToken(OR_ASSIGN);
        else if (match('|'))
            addToken(OR_OP);
        else
            addToken(PIPE);
        break;
    case '^':
        addToken(match('=') ? XOR_ASSIGN : CARET);
        break;
    case '%':
        addToken(match('=') ? MOD_ASSIGN : PERCENT);
        break;
    case '?':
        addToken(QUESTION_MARK);
        break;
    case ':':
        addToken(COLON);
        break;
    case '(':
        addToken(LEFT_PAREN);
        break;
    case ')':
        addToken(RIGHT_PAREN);
        break;
    case '{':
        addToken(LEFT_BRACE);
        break;
    case '}':
        addToken(RIGHT_BRACE);
        break;
    case ',':
        addToken(COMMA);
        break;
    case '.':
        if (peek() == '.' && peekNext() == '.')
        {
            advance();
            advance();
            addToken(ELLIPSIS);
        }
        else if (std::isdigit(peek()))
        {
            number();
        }
        else
        {
            addToken(DOT);
        }
        break;
    case '-':
        if (match('-'))
        {
            addToken(DEC_OP);
        }
        else if (match('>'))
        {
            addToken(PTR_OP);
        }
        else if (match('='))
        {
            addToken(SUB_ASSIGN);
        }
        else
        {
            addToken(MINUS);
        }
        break;
    case '+':
        if (match('+'))
        {
            addToken(INC_OP);
        }
        else if (match('='))
        {
            addToken(ADD_ASSIGN);
        }
        else
        {
            addToken(PLUS);
        }
        break;
    case ';':
        addToken(SEMI_COLON);
        break;
    case '*':
        addToken(match('=') ? MUL_ASSIGN : ASTERISK);
        break;
    case '!':
        addToken(match('=') ? NE_OP : EXCLAMATION);
        break;
    case '=':
        addToken(match('=') ? EQ_OP : ASSIGN);
        break;
    case '<':
        if (match('<'))
        {
            match('=') ? addToken(LEFT_ASSIGN) : addToken(LEFT_OP);
        }
        else if (match('='))
        {
            addToken(LE_OP);
        }
        else
        {
            addToken(LESS_THAN);
        }
        break;
    case '>':
        if (match('>'))
        {
            match('=') ? addToken(RIGHT_ASSIGN) : addToken(RIGHT_OP);
        }
        else if (match('='))
        {
            addToken(GE_OP);
        }
        else
        {
            addToken(GREATER_THAN);
        }
        break;
    case '/':
        if (match('='))
        {
            addToken(DIV_ASSIGN);
        }
        else if (match('/'))
        {
            while (peek() != '\n' && !isAtEnd())
                advance();
        }
        else if (peek() == '*')
        {
            comment();
        }
        else
        {
            addToken(SLASH);
        }
        break;
    case ' ':
    case '\r':
    case '\t':
        // Ignore whitespace.
        break;

    case '\n':
        break;
    case '"':
        string();
        break;
    case '\'':
        Char();
        break;
    case '#':
        if (hashAtCol1)
        {
            handleLineMarker(tokCol);
        }
        else
        {
            error(line, tokCol, "Unexpected character '#'");
        }
        break;
    default:
        if (std::isdigit(c))
        {
            number();
        }
        else if (c == '_' || std::isalnum(c))
        {
            identifier();
        }
        else
        {
            error(line, col, "Unexpected character");
        }
        break;
    }
}

// Parse a column-1 `# <line> ["<file>" ...]` linemarker emitted by the
// preprocessor (or external `.i` files), updating logical line/file tracking.
// Non-linemarker `#` lines are rejected when the preprocessor has already run,
// or skipped when Lexer is invoked standalone in unit tests.
void Lexer::handleLineMarker(int hashCol)
{
    while (peek() == ' ' || peek() == '\t')
        advance();

    if (std::isdigit(static_cast<unsigned char>(peek())))
    {
        std::string numStr;
        while (std::isdigit(static_cast<unsigned char>(peek())))
            numStr.push_back(advance());

        int64_t parsedLine = 1;
        const auto [ptr, ec] =
            std::from_chars(numStr.data(), numStr.data() + numStr.size(), parsedLine);
        const bool validLine =
            (ec == std::errc{} && ptr == numStr.data() + numStr.size() && parsedLine >= 0);

        while (peek() == ' ' || peek() == '\t')
            advance();

        std::string parsedFile;
        bool sawFile = false;
        if (peek() == '"')
        {
            advance(); // opening '"'
            while (!isAtEnd() && peek() != '\n' && peek() != '"')
            {
                char ch = advance();
                if (ch == '\\' && !isAtEnd() && peek() != '\n')
                {
                    char esc = advance();
                    switch (esc)
                    {
                    case '\\':
                        parsedFile.push_back('\\');
                        break;
                    case '"':
                        parsedFile.push_back('"');
                        break;
                    case 'n':
                        parsedFile.push_back('\n');
                        break;
                    case 'r':
                        parsedFile.push_back('\r');
                        break;
                    case 't':
                        parsedFile.push_back('\t');
                        break;
                    default:
                        parsedFile.push_back(esc);
                        break;
                    }
                }
                else
                {
                    parsedFile.push_back(ch);
                }
            }
            if (peek() == '"')
            {
                advance();
                sawFile = true;
            }
        }

        while (peek() != '\n' && !isAtEnd())
            advance();
        if (peek() == '\n')
            advance();

        if (validLine)
        {
            if (parsedLine < 1)
                parsedLine = 1;
            line = parsedLine > std::numeric_limits<int>::max() ? std::numeric_limits<int>::max()
                                                                : static_cast<int>(parsedLine);
            col = 1;
            atBOL = true;
            if (sawFile)
                currentFile = internFile(parsedFile);
        }
        return;
    }

    if (allowPreprocessorDirectives)
    {
        while (peek() != '\n' && !isAtEnd())
            advance();
        return;
    }

    error(line, hashCol, "Unexpected character '#'");
}

// ============================================================
// Driver and output
// ============================================================
std::vector<Token> Lexer::generateTokens()
{
    while (!isAtEnd())
    {
        start = current;
        scanToken();
    }

    addToken(EOF_TOKEN);
    return std::move(tokens);
}

void Lexer::printTokens()
{
    for (const Token &token : tokens)
    {
        std::cout << token.toString() << std::endl;
    }
}

} // namespace cc::lexer
