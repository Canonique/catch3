// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <unordered_set>
#include <vector>

#include "tools/RewriteCheck.hpp"

namespace Progmasoft::Catch3::Tools
{
    namespace
    {
        namespace fs = std::filesystem;

        // A sequence shorter than these says nothing: half of C++ is made of
        // the same few.
        constexpr std::size_t kShareLength = 8;
        constexpr std::size_t kShapeLength = 15;

        // A file with fewer tokens has no room for a design of its own.
        constexpr std::size_t kSmallestFile = 40;

        [[nodiscard]] bool
        IsNameCharacter(char ch)
        {
            return std::isalnum(static_cast<unsigned char>(ch)) != 0
                   || ch == '_';
        }

        /// The end of the string or character literal that begins at `start`.
        [[nodiscard]] std::size_t
        EndOfLiteral(std::string_view text, std::size_t start)
        {
            for (std::size_t at = start + 1; at < text.size(); ++at)
            {
                if (text[at] == '\\')
                {
                    ++at;
                }
                else if (text[at] == text[start] || text[at] == '\n')
                {
                    return at + 1;
                }
            }
            return text.size();
        }

        [[nodiscard]] bool
        IsKeyword(const std::string &token)
        {
            static const std::unordered_set<std::string> kKeywords{
                "auto",      "bool",     "break",         "case",
                "catch",     "char",     "class",         "const",
                "constexpr", "continue", "decltype",      "default",
                "delete",    "do",       "double",        "else",
                "enum",      "explicit", "false",         "final",
                "float",     "for",      "friend",        "if",
                "inline",    "int",      "long",          "mutable",
                "namespace", "new",      "noexcept",      "nullptr",
                "operator",  "override", "private",       "protected",
                "public",    "return",   "short",         "sizeof",
                "static",    "struct",   "static_assert", "static_cast",
                "switch",    "template", "this",          "throw",
                "true",      "try",      "typedef",       "typename",
                "unsigned",  "using",    "virtual",       "void",
                "while",
            };
            return kKeywords.count(token) != 0;
        }

        /// The tokens with every name but the keywords replaced by one.
        [[nodiscard]] std::vector<std::string>
        ShapeOf(std::vector<std::string> tokens)
        {
            for (auto &token : tokens)
            {
                const bool isName
                    = IsNameCharacter(token.front())
                      && std::isdigit(static_cast<unsigned char>(token.front()))
                             == 0;
                if (isName && !IsKeyword(token))
                {
                    token = "name";
                }
            }
            return tokens;
        }

        [[nodiscard]] std::string
        SequenceAt(const std::vector<std::string> &tokens,
                   std::size_t start,
                   std::size_t length)
        {
            std::string sequence;
            for (std::size_t i = start; i < start + length; ++i)
            {
                sequence += tokens[i];
                sequence.push_back('\n');
            }
            return sequence;
        }

        /// Percent of `tokens` that lie in a sequence of `length` tokens that
        /// one of `others` has as well.
        [[nodiscard]] std::size_t
        PercentShared(const std::vector<std::string> &tokens,
                      const std::vector<std::vector<std::string>> &others,
                      std::size_t length)
        {
            std::unordered_set<std::string> known;
            for (const auto &other : others)
            {
                for (std::size_t i = 0; i + length <= other.size(); ++i)
                {
                    known.insert(SequenceAt(other, i, length));
                }
            }
            std::size_t shared = 0;
            std::size_t counted = 0;
            for (std::size_t i = 0; i + length <= tokens.size(); ++i)
            {
                if (known.count(SequenceAt(tokens, i, length)) != 0)
                {
                    // Sequences overlap; each token counts once.
                    shared += i + length - std::max(i, counted);
                    counted = i + length;
                }
            }
            return tokens.empty() ? 0 : shared * 100 / tokens.size();
        }

        void
        ReportShare(std::string_view path,
                    std::size_t percent,
                    std::size_t limit,
                    std::string_view what,
                    Problems &problems)
        {
            if (percent > limit)
            {
                problems.push_back(
                    std::string{ path } + ": " + std::to_string(percent)
                    + " % of its " + std::string{ what }
                    + " is Catch2's (limit " + std::to_string(limit) + " %)");
            }
        }

        [[nodiscard]] bool
        IsSafeGitToken(std::string_view token)
        {
            if (token.empty())
            {
                return false;
            }
            return std::all_of(token.begin(), token.end(), [](char ch) {
                const auto uch = static_cast<unsigned char>(ch);
                return std::isalnum(uch) != 0 || ch == '.' || ch == '_'
                       || ch == '-' || ch == '/';
            });
        }

        [[nodiscard]] std::optional<std::string>
        GitShowFile(const fs::path &root,
                    std::string_view baseRef,
                    std::string_view path)
        {
            if (!IsSafeGitToken(baseRef) || !IsSafeGitToken(path))
            {
                return std::nullopt;
            }
            std::error_code error;
            const auto previous = fs::current_path(error);
            if (error)
            {
                return std::nullopt;
            }
            fs::current_path(root, error);
            if (error)
            {
                return std::nullopt;
            }

            std::string command = "git show ";
            command += baseRef;
            command.push_back(':');
            command += path;
#if defined(_WIN32)
            command += " 2>nul";
            auto *pipe = _popen(command.c_str(), "rb");
#else
            command += " 2>/dev/null";
            auto *pipe = popen(command.c_str(), "r");
#endif
            std::optional<std::string> output;
            if (pipe != nullptr)
            {
                std::string raw;
                std::array<char, 4096> buffer{};
                std::size_t count = 0;
                while (
                    (count = std::fread(buffer.data(), 1, buffer.size(), pipe))
                    != 0)
                {
                    raw.append(buffer.data(), count);
                }
#if defined(_WIN32)
                const int status = _pclose(pipe);
#else
                const int status = pclose(pipe);
#endif
                if (status == 0)
                {
                    std::string normalized;
                    normalized.reserve(raw.size());
                    for (std::size_t i = 0; i < raw.size(); ++i)
                    {
                        if (raw[i] != '\r' || i + 1 == raw.size()
                            || raw[i + 1] != '\n')
                        {
                            normalized.push_back(raw[i]);
                        }
                    }
                    output = std::move(normalized);
                }
            }
            fs::current_path(previous, error);
            return output;
        }
    } // namespace

    std::vector<std::string>
    RewriteTokens(std::string_view text)
    {
        std::vector<std::string> tokens;
        bool lineIsEmpty = true;
        std::size_t at = 0;
        while (at < text.size())
        {
            const char ch = text[at];
            const auto rest = text.substr(at);
            std::size_t end = at + 1;
            if (StartsWith(rest, "//")
                || (lineIsEmpty
                    && (StartsWith(rest, "#include")
                        || StartsWith(rest, "#pragma once"))))
            {
                at = std::min(text.find('\n', at), text.size());
                continue;
            }
            if (StartsWith(rest, "/*"))
            {
                const auto close = text.find("*/", at + 2);
                at = close == std::string_view::npos ? text.size() : close + 2;
                continue;
            }
            if (std::isspace(static_cast<unsigned char>(ch)) != 0)
            {
                lineIsEmpty = lineIsEmpty || ch == '\n';
                ++at;
                continue;
            }
            if (ch == '"' || ch == '\'')
            {
                end = EndOfLiteral(text, at);
            }
            else if (IsNameCharacter(ch))
            {
                while (end < text.size() && IsNameCharacter(text[end]))
                {
                    ++end;
                }
            }
            tokens.emplace_back(text.substr(at, end - at));
            lineIsEmpty = false;
            at = end;
        }
        return tokens;
    }

    void
    CheckRewriteSimilarity(std::string_view rewrittenPath,
                           std::string_view rewrittenText,
                           const std::vector<std::string> &upstreamTexts,
                           const RewriteLimits &limits,
                           Problems &problems)
    {
        if (rewrittenText.find("Copyright Catch2 Authors")
                != std::string_view::npos
            || rewrittenText.find("BSL-1.0") != std::string_view::npos)
        {
            problems.push_back(std::string{ rewrittenPath }
                               + ": rewritten file still mentions Catch2 "
                                 "copyright or BSL-1.0");
        }
        const auto tokens = RewriteTokens(rewrittenText);
        if (tokens.size() < kSmallestFile)
        {
            return;
        }
        std::vector<std::vector<std::string>> upstream;
        std::vector<std::vector<std::string>> upstreamShapes;
        for (const auto &text : upstreamTexts)
        {
            upstream.push_back(RewriteTokens(text));
            upstreamShapes.push_back(ShapeOf(upstream.back()));
        }
        ReportShare(rewrittenPath,
                    PercentShared(tokens, upstream, kShareLength),
                    limits.Share,
                    "code",
                    problems);
        ReportShare(
            rewrittenPath,
            PercentShared(ShapeOf(tokens), upstreamShapes, kShapeLength),
            limits.Shape,
            "structure, whatever the names,",
            problems);
    }

    void
    CheckRewrites(const fs::path &root,
                  std::string_view baseRef,
                  const RewriteLimits &limits,
                  Problems &problems)
    {
        const auto entries = RewrittenFiles(root, problems);
        // Code that moved from one file to another is still Catch2's.
        std::vector<std::string> upstreamTexts;
        std::set<std::string> read;
        for (const auto &entry : entries)
        {
            if (!read.insert(entry.UpstreamPath).second)
            {
                continue;
            }
            auto text = GitShowFile(root, baseRef, entry.UpstreamPath);
            if (!text)
            {
                problems.push_back(entry.Path + ": cannot read baseline "
                                   + std::string{ baseRef } + ":"
                                   + entry.UpstreamPath
                                   + " from Git (fetch that commit)");
                continue;
            }
            upstreamTexts.push_back(std::move(*text));
        }
        for (const auto &entry : entries)
        {
            const auto text = ReadOrReport(root / entry.Path, problems);
            CheckRewriteSimilarity(entry.Path,
                                   text,
                                   upstreamTexts,
                                   limits,
                                   problems);
        }
    }
} // namespace Progmasoft::Catch3::Tools
