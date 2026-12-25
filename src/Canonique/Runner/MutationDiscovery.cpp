// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Runner/Mutation.hpp>
#include <Progmasoft/Runner/Git.hpp>
#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace Canonique::Catch3::Runner
{
    namespace
    {
        using Progmasoft::Catch3::Runner::SameSourceFile;

        enum class TokenKind : std::uint8_t
        {
            kIdentifier,
            kNumber,
            kOperator,
            kPunct,
            kString,
            kChar,
        };

        struct Token final
        {
            TokenKind kind = TokenKind::kPunct;
            std::size_t offset = 0;
            std::size_t length = 0;
            std::size_t line = 1;
            std::size_t column = 1;
            std::string_view text;
        };

        bool
        IsIdentStart(char ch) noexcept
        {
            const auto uch = static_cast<unsigned char>(ch);
            return std::isalpha(uch) != 0 || ch == '_';
        }

        bool
        IsIdentChar(char ch) noexcept
        {
            const auto uch = static_cast<unsigned char>(ch);
            return std::isalnum(uch) != 0 || ch == '_';
        }

        bool
        IsDigit(char ch) noexcept
        {
            return ch >= '0' && ch <= '9';
        }

        bool
        HasPrefix(std::string_view text, std::string_view prefix) noexcept
        {
            return text.size() >= prefix.size()
                   && text.substr(0, prefix.size()) == prefix;
        }

        struct LexerCursor final
        {
            std::string_view source;
            std::size_t pos = 0;
            std::size_t line = 1;
            std::size_t column = 1;
            bool atLineStart = true;

            void
            Advance() noexcept
            {
                if (pos >= source.size())
                {
                    return;
                }
                if (source[pos] == '\n')
                {
                    ++line;
                    column = 1;
                    atLineStart = true;
                }
                else
                {
                    if (source[pos] != ' ' && source[pos] != '\t'
                        && source[pos] != '\r')
                    {
                        atLineStart = false;
                    }
                    ++column;
                }
                ++pos;
            }
        };

        /// Returns the prefix length (including the opening `"`) if `rest`
        /// starts a C++ raw string literal (`R"`, `u8R"`, `uR"`, `UR"`, `LR"`).
        std::size_t
        RawStringPrefixLength(std::string_view rest) noexcept
        {
            constexpr std::array<std::string_view, 5> kPrefixes = {
                "u8R\"", "uR\"", "UR\"", "LR\"", "R\"",
            };
            const auto found = std::find_if(kPrefixes.begin(),
                                            kPrefixes.end(),
                                            [rest](std::string_view prefix) {
                                                return HasPrefix(rest, prefix);
                                            });
            return found != kPrefixes.end() ? found->size() : 0;
        }

        /// Returns the encoding prefix length (excluding the opening quote) if
        /// `rest` starts a prefixed string or character literal (`u8"`, `u"`,
        /// `U"`, `L"`, `u8'`, `u'`, `U'`, `L'`).
        std::size_t
        EncodedLiteralPrefixLength(std::string_view rest) noexcept
        {
            if (rest.size() >= 3 && rest[0] == 'u' && rest[1] == '8'
                && (rest[2] == '"' || rest[2] == '\''))
            {
                return 2;
            }
            if (rest.size() >= 2
                && (rest[0] == 'u' || rest[0] == 'U' || rest[0] == 'L')
                && (rest[1] == '"' || rest[1] == '\''))
            {
                return 1;
            }
            return 0;
        }

        /// Lexical scanner for C/C++ source code that skips comments,
        /// preprocessor directives, and string/character contents while
        /// preserving exact byte offsets and line/column coordinates.
        std::vector<Token>
        TokenizeCpp(std::string_view source)
        {
            std::vector<Token> tokens;
            LexerCursor cursor{ source };

            while (cursor.pos < source.size())
            {
                const char ch = source[cursor.pos];

                if (ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n')
                {
                    cursor.Advance();
                    continue;
                }

                // Line comment.
                if (ch == '/' && cursor.pos + 1 < source.size()
                    && source[cursor.pos + 1] == '/')
                {
                    while (cursor.pos < source.size()
                           && source[cursor.pos] != '\n')
                    {
                        cursor.Advance();
                    }
                    continue;
                }

                // Block comment.
                if (ch == '/' && cursor.pos + 1 < source.size()
                    && source[cursor.pos + 1] == '*')
                {
                    cursor.Advance();
                    cursor.Advance();
                    while (cursor.pos + 1 < source.size()
                           && !(source[cursor.pos] == '*'
                                && source[cursor.pos + 1] == '/'))
                    {
                        cursor.Advance();
                    }
                    if (cursor.pos + 1 < source.size())
                    {
                        cursor.Advance();
                        cursor.Advance();
                    }
                    continue;
                }

                // Preprocessor directive line (including backslash
                // continuations).
                if (ch == '#' && cursor.atLineStart)
                {
                    bool escaped = false;
                    while (cursor.pos < source.size())
                    {
                        const char cur = source[cursor.pos];
                        if (cur == '\n')
                        {
                            cursor.Advance();
                            if (!escaped)
                            {
                                break;
                            }
                            escaped = false;
                            continue;
                        }
                        if (cur == '\\')
                        {
                            escaped = true;
                        }
                        else if (cur != '\r' && cur != ' ' && cur != '\t')
                        {
                            escaped = false;
                        }
                        cursor.Advance();
                    }
                    continue;
                }

                // Raw string literal: [u8|u|U|L]R"delim(...)delim".
                if (const std::size_t rawPrefix
                    = RawStringPrefixLength(source.substr(cursor.pos));
                    rawPrefix > 0)
                {
                    const std::size_t startOffset = cursor.pos;
                    const std::size_t startLine = cursor.line;
                    const std::size_t startColumn = cursor.column;
                    for (std::size_t i = 0; i < rawPrefix; ++i)
                    {
                        cursor.Advance();
                    }
                    const std::size_t delimStart = cursor.pos;
                    while (cursor.pos < source.size()
                           && source[cursor.pos] != '('
                           && source[cursor.pos] != '\n')
                    {
                        cursor.Advance();
                    }
                    if (cursor.pos < source.size() && source[cursor.pos] == '(')
                    {
                        const std::string_view delim
                            = source.substr(delimStart,
                                            cursor.pos - delimStart);
                        cursor.Advance();
                        const std::string terminator
                            = ")" + std::string{ delim } + '"';
                        while (cursor.pos < source.size()
                               && !HasPrefix(source.substr(cursor.pos),
                                             terminator))
                        {
                            cursor.Advance();
                        }
                        for (std::size_t i = 0; i < terminator.size()
                                                && cursor.pos < source.size();
                             ++i)
                        {
                            cursor.Advance();
                        }
                    }
                    tokens.push_back(
                        { TokenKind::kString,
                          startOffset,
                          cursor.pos - startOffset,
                          startLine,
                          startColumn,
                          source.substr(startOffset,
                                        cursor.pos - startOffset) });
                    continue;
                }

                // Regular or encoding-prefixed string or character literal.
                if (const std::size_t encodedPrefix
                    = EncodedLiteralPrefixLength(source.substr(cursor.pos));
                    encodedPrefix > 0 || ch == '"' || ch == '\'')
                {
                    const std::size_t startOffset = cursor.pos;
                    const std::size_t startLine = cursor.line;
                    const std::size_t startColumn = cursor.column;
                    for (std::size_t i = 0; i < encodedPrefix; ++i)
                    {
                        cursor.Advance();
                    }
                    const char quote = source[cursor.pos];
                    cursor.Advance();
                    while (cursor.pos < source.size()
                           && source[cursor.pos] != quote)
                    {
                        if (source[cursor.pos] == '\\'
                            && cursor.pos + 1 < source.size())
                        {
                            cursor.Advance();
                        }
                        cursor.Advance();
                    }
                    if (cursor.pos < source.size()
                        && source[cursor.pos] == quote)
                    {
                        cursor.Advance();
                    }
                    tokens.push_back(
                        { quote == '"' ? TokenKind::kString : TokenKind::kChar,
                          startOffset,
                          cursor.pos - startOffset,
                          startLine,
                          startColumn,
                          source.substr(startOffset,
                                        cursor.pos - startOffset) });
                    continue;
                }

                // Identifier or keyword.
                if (IsIdentStart(ch))
                {
                    const std::size_t startOffset = cursor.pos;
                    const std::size_t startLine = cursor.line;
                    const std::size_t startColumn = cursor.column;
                    while (cursor.pos < source.size()
                           && IsIdentChar(source[cursor.pos]))
                    {
                        cursor.Advance();
                    }
                    tokens.push_back(
                        { TokenKind::kIdentifier,
                          startOffset,
                          cursor.pos - startOffset,
                          startLine,
                          startColumn,
                          source.substr(startOffset,
                                        cursor.pos - startOffset) });
                    continue;
                }

                // Numeric literal (including hex/float/exponent/suffixes).
                if (IsDigit(ch))
                {
                    const std::size_t startOffset = cursor.pos;
                    const std::size_t startLine = cursor.line;
                    const std::size_t startColumn = cursor.column;
                    while (cursor.pos < source.size())
                    {
                        const char cur = source[cursor.pos];
                        if ((cur == 'e' || cur == 'E' || cur == 'p'
                             || cur == 'P')
                            && cursor.pos + 1 < source.size()
                            && (source[cursor.pos + 1] == '+'
                                || source[cursor.pos + 1] == '-'))
                        {
                            cursor.Advance();
                            cursor.Advance();
                            continue;
                        }
                        if (IsIdentChar(cur) || cur == '.' || cur == '\'')
                        {
                            cursor.Advance();
                            continue;
                        }
                        break;
                    }
                    tokens.push_back(
                        { TokenKind::kNumber,
                          startOffset,
                          cursor.pos - startOffset,
                          startLine,
                          startColumn,
                          source.substr(startOffset,
                                        cursor.pos - startOffset) });
                    continue;
                }

                // Multi-character operators (longest match first).
                const std::size_t startOffset = cursor.pos;
                const std::size_t startLine = cursor.line;
                const std::size_t startColumn = cursor.column;
                const std::string_view rest = source.substr(cursor.pos);

                constexpr std::array<std::string_view, 22> kMultiOps = {
                    "<<=", ">>=", "<=>", "->*", "==", "!=", "<=", ">=",
                    "&&",  "||",  "++",  "--",  "->", "::", "<<", ">>",
                    "+=",  "-=",  "*=",  "/=",  "%=", "&=",
                };
                const auto matchedIt
                    = std::find_if(kMultiOps.begin(),
                                   kMultiOps.end(),
                                   [rest](std::string_view op) {
                                       return HasPrefix(rest, op);
                                   });
                if (matchedIt != kMultiOps.end())
                {
                    const std::string_view matchedOp = *matchedIt;
                    for (std::size_t i = 0; i < matchedOp.size(); ++i)
                    {
                        cursor.Advance();
                    }
                    tokens.push_back({ TokenKind::kOperator,
                                       startOffset,
                                       matchedOp.size(),
                                       startLine,
                                       startColumn,
                                       matchedOp });
                    continue;
                }

                // Single-character operator or punctuation.
                cursor.Advance();
                const bool isSingleOp = ch == '<' || ch == '>' || ch == '+'
                                        || ch == '-' || ch == '*' || ch == '/'
                                        || ch == '%' || ch == '=' || ch == '!'
                                        || ch == '&' || ch == '|' || ch == '^'
                                        || ch == '~' || ch == '.';
                tokens.push_back(
                    { isSingleOp ? TokenKind::kOperator : TokenKind::kPunct,
                      startOffset,
                      1,
                      startLine,
                      startColumn,
                      source.substr(startOffset, 1) });
            }
            return tokens;
        }

        bool
        IsControlOrTypeKeyword(std::string_view word) noexcept
        {
            constexpr std::array<std::string_view, 47> kWords = {
                "alignas",   "alignof",  "auto",     "bool",      "break",
                "case",      "catch",    "char",     "class",     "co_await",
                "co_return", "co_yield", "const",    "constexpr", "continue",
                "decltype",  "default",  "delete",   "do",        "double",
                "else",      "enum",     "explicit", "extern",    "float",
                "for",       "friend",   "goto",     "if",        "inline",
                "int",       "long",     "mutable",  "namespace", "new",
                "noexcept",  "operator", "return",   "short",     "signed",
                "sizeof",    "static",   "struct",   "switch",    "template",
                "throw",     "typename",
            };
            return std::find(kWords.begin(), kWords.end(), word)
                   != kWords.end();
        }

        bool
        IsTypeSpecifierKeyword(std::string_view word) noexcept
        {
            constexpr std::array<std::string_view, 18> kTypes = {
                "auto",   "bool",     "char",  "class",    "const", "double",
                "enum",   "float",    "int",   "long",     "short", "signed",
                "struct", "typename", "union", "unsigned", "void",  "volatile",
            };
            return std::find(kTypes.begin(), kTypes.end(), word)
                   != kTypes.end();
        }

        bool
        IsTemplateCastOrKeyword(std::string_view word) noexcept
        {
            return word == "template" || word == "operator"
                   || word == "static_cast" || word == "dynamic_cast"
                   || word == "const_cast" || word == "reinterpret_cast"
                   || word == "bit_cast";
        }

        bool
        IsTestFrameworkMacro(std::string_view name) noexcept
        {
            constexpr std::array<std::string_view, 19> kPrefixes = {
                "REQUIRE",  "CHECK", "CATCH_",  "TEST_CASE", "SECTION",
                "SCENARIO", "GIVEN", "WHEN",    "THEN",      "AND_WHEN",
                "AND_THEN", "INFO",  "CAPTURE", "SUCCEED",   "FAIL",
                "SKIP",     "WARN",  "STATIC_", "BENCHMARK",
            };
            return std::any_of(kPrefixes.begin(),
                               kPrefixes.end(),
                               [name](std::string_view prefix) {
                                   return HasPrefix(name, prefix);
                               });
        }

        /// Heuristically determines whether `<` or `>` at `index` belongs to a
        /// C++ template parameter/argument list rather than a relational
        /// comparison.
        bool
        LooksLikeTemplateBracket(const std::vector<Token> &tokens,
                                 std::size_t index) noexcept
        {
            if (index == 0)
            {
                return true;
            }
            const Token &prev = tokens[index - 1];
            if (prev.text == "operator" || IsTemplateCastOrKeyword(prev.text))
            {
                return true;
            }
            if (tokens[index].text == "<")
            {
                if (prev.kind == TokenKind::kIdentifier && index >= 2
                    && tokens[index - 2].text == "::")
                {
                    return true;
                }
                std::size_t depth = 1;
                std::size_t scan = index + 1;
                const std::size_t scanLimit
                    = std::min<std::size_t>(tokens.size(), index + 25);
                bool sawTypeKeyword = false;
                while (scan < scanLimit && depth > 0)
                {
                    const std::string_view tok = tokens[scan].text;
                    if (tok == ";" || tok == "{" || tok == "}" || tok == "&&"
                        || tok == "||" || tok == "==" || tok == "!=")
                    {
                        return false;
                    }
                    if (tok == "<")
                    {
                        ++depth;
                    }
                    else if (tok == ">")
                    {
                        --depth;
                    }
                    else if (tok == ">>")
                    {
                        depth = depth > 2 ? depth - 2 : 0;
                    }
                    else if (IsTypeSpecifierKeyword(tok) || tok == "::")
                    {
                        sawTypeKeyword = true;
                    }
                    ++scan;
                }
                if (depth == 0 && scan < tokens.size())
                {
                    const Token &after = tokens[scan];
                    if (sawTypeKeyword || after.text == "::"
                        || after.text == "(" || after.text == "{"
                        || after.kind == TokenKind::kIdentifier)
                    {
                        return true;
                    }
                }
                return false;
            }
            std::size_t depth = 1;
            for (std::size_t back = index; back > 0 && index - back <= 24;
                 --back)
            {
                const std::string_view tok = tokens[back - 1].text;
                if (tok == ";" || tok == "{" || tok == "}" || tok == "&&"
                    || tok == "||" || tok == "==" || tok == "!=")
                {
                    return false;
                }
                if (tok == ">")
                {
                    ++depth;
                }
                else if (tok == "<")
                {
                    --depth;
                    if (depth == 0)
                    {
                        return LooksLikeTemplateBracket(tokens, back - 1);
                    }
                }
            }
            return false;
        }

        bool
        IsExpressionIntroducer(std::string_view tok) noexcept
        {
            constexpr std::array<std::string_view, 31> kIntroducers = {
                "return", "=",  "+=", "-=", "*=", "/=", "%=", "+",
                "-",      "*",  "/",  "%",  "==", "!=", "<",  "<=",
                ">",      ">=", "&&", "||", "?",  ":",  "!",  "~",
                "<<",     ">>", "&",  "|",  "^",  "[",  ".",
            };
            return tok == "->"
                   || std::find(kIntroducers.begin(), kIntroducers.end(), tok)
                          != kIntroducers.end();
        }

        bool
        LooksLikeBinaryArithmetic(const std::vector<Token> &tokens,
                                  std::size_t index) noexcept
        {
            if (index == 0 || index + 1 >= tokens.size())
            {
                return false;
            }
            const Token &prev = tokens[index - 1];
            const Token &next = tokens[index + 1];
            if (prev.text == "operator")
            {
                return false;
            }
            const bool prevIsValue = prev.kind == TokenKind::kNumber
                                     || prev.text == ")" || prev.text == "]"
                                     || (prev.kind == TokenKind::kIdentifier
                                         && !IsControlOrTypeKeyword(prev.text)
                                         && !IsTypeSpecifierKeyword(prev.text));
            if (!prevIsValue)
            {
                return false;
            }
            const bool nextIsValue = next.kind == TokenKind::kNumber
                                     || next.text == "("
                                     || next.kind == TokenKind::kChar
                                     || (next.kind == TokenKind::kIdentifier
                                         && !IsControlOrTypeKeyword(next.text)
                                         && !IsTypeSpecifierKeyword(next.text));
            if (!nextIsValue)
            {
                return false;
            }
            if (tokens[index].text == "*"
                && prev.kind == TokenKind::kIdentifier)
            {
                // Walk past any leading `ns::` qualifier chain on the left
                // operand so we inspect the token introducing the operand.
                std::size_t lhsStart = index - 1;
                while (lhsStart >= 2 && tokens[lhsStart - 1].text == "::"
                       && tokens[lhsStart - 2].kind == TokenKind::kIdentifier)
                {
                    lhsStart -= 2;
                }
                if (lhsStart > 0 && tokens[lhsStart - 1].text == "::")
                {
                    --lhsStart;
                }
                const bool inExpressionContext
                    = lhsStart > 0
                      && IsExpressionIntroducer(tokens[lhsStart - 1].text);
                if (inExpressionContext)
                {
                    return true;
                }
                // Outside expression context, `Type *name` (qualified or
                // followed by declaration punctuation) is a pointer
                // declaration rather than multiplication.
                if (index >= 2 && tokens[index - 2].text == "::")
                {
                    return false;
                }
                if (next.kind == TokenKind::kIdentifier
                    && index + 2 < tokens.size()
                    && (tokens[index + 2].text == "="
                        || tokens[index + 2].text == ";"
                        || tokens[index + 2].text == ","
                        || tokens[index + 2].text == ")"))
                {
                    return false;
                }
            }
            return true;
        }

        bool
        IsPlainDecimalInteger(std::string_view text) noexcept
        {
            if (text.empty() || text.size() > 10)
            {
                return false;
            }
            if (text.size() > 1 && text.front() == '0')
            {
                return false;
            }
            return std::all_of(text.begin(), text.end(), IsDigit);
        }

        bool
        ShouldMutateIntegerConstant(const std::vector<Token> &tokens,
                                    std::size_t index) noexcept
        {
            if (!IsPlainDecimalInteger(tokens[index].text))
            {
                return false;
            }
            if (index > 0)
            {
                const std::string_view prev = tokens[index - 1].text;
                if (prev == "case" || prev == "[" || prev == ":")
                {
                    return false;
                }
                if (prev == "=" && tokens[index].text == "0" && index >= 2
                    && (tokens[index - 2].text == ")"
                        || tokens[index - 2].text == "const"
                        || tokens[index - 2].text == "noexcept"
                        || tokens[index - 2].text == "override"))
                {
                    return false;
                }
            }
            if (index + 1 < tokens.size() && tokens[index + 1].text == "]")
            {
                return false;
            }
            return true;
        }

        /// Matches a standalone statement call `<chain>(...);` starting at
        /// `index`. Returns the token index of `;`, or `0` on mismatch.
        std::size_t
        MatchRemovableCallStatement(const std::vector<Token> &tokens,
                                    std::size_t index) noexcept
        {
            if (index >= tokens.size())
            {
                return 0;
            }
            if (index > 0)
            {
                const std::string_view prev = tokens[index - 1].text;
                if (prev != ";" && prev != "{" && prev != "}")
                {
                    return 0;
                }
            }
            std::size_t cursor = index;
            if (tokens[cursor].text == "::")
            {
                ++cursor;
            }
            if (cursor >= tokens.size()
                || tokens[cursor].kind != TokenKind::kIdentifier
                || IsControlOrTypeKeyword(tokens[cursor].text)
                || IsTypeSpecifierKeyword(tokens[cursor].text))
            {
                return 0;
            }
            std::string_view callee = tokens[cursor].text;
            ++cursor;
            while (cursor + 1 < tokens.size()
                   && (tokens[cursor].text == "." || tokens[cursor].text == "->"
                       || tokens[cursor].text == "::")
                   && tokens[cursor + 1].kind == TokenKind::kIdentifier)
            {
                callee = tokens[cursor + 1].text;
                cursor += 2;
            }
            if (IsTestFrameworkMacro(callee))
            {
                return 0;
            }
            if (cursor >= tokens.size() || tokens[cursor].text != "(")
            {
                return 0;
            }
            std::size_t depth = 1;
            ++cursor;
            while (cursor < tokens.size() && depth > 0)
            {
                if (tokens[cursor].text == "(")
                {
                    ++depth;
                }
                else if (tokens[cursor].text == ")")
                {
                    --depth;
                }
                else if (tokens[cursor].text == "{"
                         || tokens[cursor].text == "}"
                         || tokens[cursor].text == ";")
                {
                    return 0;
                }
                ++cursor;
            }
            if (depth != 0 || cursor >= tokens.size()
                || tokens[cursor].text != ";")
            {
                return 0;
            }
            return cursor;
        }

        std::vector<std::string>
        CoveringTestsForLine(const CoverageImpactMap *coverageMap,
                             const std::filesystem::path &file,
                             std::size_t line)
        {
            std::vector<std::string> names;
            if (coverageMap == nullptr)
            {
                return names;
            }
            for (const auto &test : coverageMap->Tests())
            {
                bool hit = false;
                for (const auto &covered : test.files)
                {
                    if (!SameSourceFile(file, covered.file))
                    {
                        continue;
                    }
                    if (std::binary_search(covered.lines.begin(),
                                           covered.lines.end(),
                                           line))
                    {
                        hit = true;
                        break;
                    }
                }
                if (hit)
                {
                    names.push_back(test.name);
                }
            }
            std::sort(names.begin(), names.end());
            names.erase(std::unique(names.begin(), names.end()), names.end());
            return names;
        }

        bool
        LineMatchesChangedFilter(
            const std::vector<ChangedFileLines> *changedLines,
            const std::filesystem::path &file,
            std::size_t line)
        {
            if (changedLines == nullptr)
            {
                return true;
            }
            return std::any_of(
                changedLines->begin(),
                changedLines->end(),
                [&file, line](const ChangedFileLines &changed) {
                    if (!SameSourceFile(file, changed.file))
                    {
                        return false;
                    }
                    return changed.wholeFile
                           || std::binary_search(changed.newLines.begin(),
                                                 changed.newLines.end(),
                                                 line)
                           || std::binary_search(changed.oldLines.begin(),
                                                 changed.oldLines.end(),
                                                 line);
                });
        }
    } // namespace

    std::string_view
    MutantKindName(MutantKind kind) noexcept
    {
        switch (kind)
        {
            case MutantKind::kComparison:
                return "comparison";
            case MutantKind::kLogical:
                return "logical";
            case MutantKind::kArithmetic:
                return "arithmetic";
            case MutantKind::kConstant:
                return "constant";
            case MutantKind::kRemovedCall:
                return "removed-call";
        }
        return "unknown";
    }

    std::string_view
    MutantStatusName(MutantStatus status) noexcept
    {
        switch (status)
        {
            case MutantStatus::kPending:
                return "pending";
            case MutantStatus::kKilled:
                return "killed";
            case MutantStatus::kSurvived:
                return "survived";
            case MutantStatus::kTimedOut:
                return "timed-out";
            case MutantStatus::kBuildError:
                return "build-error";
            case MutantStatus::kNoCoveringTests:
                return "no-covering-tests";
        }
        return "unknown";
    }

    std::vector<MutantCandidate>
    DiscoverMutantsInSource(const std::filesystem::path &file,
                            std::string_view source,
                            const CoverageImpactMap *coverageMap,
                            const std::vector<ChangedFileLines> *changedLines)
    {
        const auto tokens = TokenizeCpp(source);
        std::vector<MutantCandidate> candidates;

        const auto emit = [&](std::size_t offset,
                              std::size_t length,
                              std::size_t line,
                              std::size_t column,
                              MutantKind kind,
                              std::string original,
                              std::string replacement) {
            if (!LineMatchesChangedFilter(changedLines, file, line))
            {
                return;
            }
            MutantCandidate candidate;
            candidate.file = file;
            candidate.line = line;
            candidate.column = column;
            candidate.offset = offset;
            candidate.length = length;
            candidate.kind = kind;
            candidate.original = std::move(original);
            candidate.replacement = std::move(replacement);
            candidate.coveringTests
                = CoveringTestsForLine(coverageMap, file, line);
            candidates.push_back(std::move(candidate));
        };

        for (std::size_t index = 0; index < tokens.size(); ++index)
        {
            const Token &token = tokens[index];

            if (const std::size_t semiIndex
                = MatchRemovableCallStatement(tokens, index);
                semiIndex > index)
            {
                const std::size_t startOffset = token.offset;
                const std::size_t endOffset
                    = tokens[semiIndex].offset + tokens[semiIndex].length;
                emit(startOffset,
                     endOffset - startOffset,
                     token.line,
                     token.column,
                     MutantKind::kRemovedCall,
                     std::string{
                         source.substr(startOffset, endOffset - startOffset) },
                     "(void)0;");
            }

            if (token.kind == TokenKind::kOperator
                && (index == 0 || tokens[index - 1].text != "operator"))
            {
                if (token.text == "==")
                {
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         "==",
                         "!=");
                    continue;
                }
                if (token.text == "!=")
                {
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         "!=",
                         "==");
                    continue;
                }
                if (token.text == "<=")
                {
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         "<=",
                         "<");
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         "<=",
                         ">");
                    continue;
                }
                if (token.text == ">=")
                {
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         ">=",
                         ">");
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         ">=",
                         "<");
                    continue;
                }
                if (token.text == "<"
                    && !LooksLikeTemplateBracket(tokens, index))
                {
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         "<",
                         "<=");
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         "<",
                         ">=");
                    continue;
                }
                if (token.text == ">"
                    && !LooksLikeTemplateBracket(tokens, index))
                {
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         ">",
                         ">=");
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kComparison,
                         ">",
                         "<=");
                    continue;
                }
                if (token.text == "&&")
                {
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kLogical,
                         "&&",
                         "||");
                    continue;
                }
                if (token.text == "||")
                {
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kLogical,
                         "||",
                         "&&");
                    continue;
                }
                if ((token.text == "+" || token.text == "-" || token.text == "*"
                     || token.text == "/")
                    && LooksLikeBinaryArithmetic(tokens, index))
                {
                    std::string flipped;
                    if (token.text == "+")
                    {
                        flipped = "-";
                    }
                    else if (token.text == "-")
                    {
                        flipped = "+";
                    }
                    else if (token.text == "*")
                    {
                        flipped = "/";
                    }
                    else
                    {
                        flipped = "*";
                    }
                    emit(token.offset,
                         token.length,
                         token.line,
                         token.column,
                         MutantKind::kArithmetic,
                         std::string{ token.text },
                         std::move(flipped));
                    continue;
                }
            }

            if (token.kind == TokenKind::kIdentifier
                && (token.text == "true" || token.text == "false"))
            {
                emit(token.offset,
                     token.length,
                     token.line,
                     token.column,
                     MutantKind::kConstant,
                     std::string{ token.text },
                     token.text == "true" ? "false" : "true");
                continue;
            }
            if (token.kind == TokenKind::kNumber
                && ShouldMutateIntegerConstant(tokens, index))
            {
                std::string replacement = "0";
                if (token.text == "0")
                {
                    replacement = "1";
                }
                emit(token.offset,
                     token.length,
                     token.line,
                     token.column,
                     MutantKind::kConstant,
                     std::string{ token.text },
                     std::move(replacement));
            }
        }

        for (std::size_t i = 0; i < candidates.size(); ++i)
        {
            candidates[i].id = "m" + std::to_string(i + 1);
        }
        return candidates;
    }

    std::string
    ApplyMutantToSource(std::string_view source, const MutantCandidate &mutant)
    {
        if (mutant.offset > source.size()
            || mutant.length > source.size() - mutant.offset)
        {
            return std::string{ source };
        }
        std::string mutated;
        mutated.reserve(source.size() - mutant.length
                        + mutant.replacement.size());
        mutated.append(source.substr(0, mutant.offset));
        mutated.append(mutant.replacement);
        mutated.append(source.substr(mutant.offset + mutant.length));
        return mutated;
    }
} // namespace Canonique::Catch3::Runner
