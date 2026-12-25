// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "tools/RewriteCheck.hpp"

namespace Progmasoft::Catch3::Tools
{
    namespace
    {
        namespace fs = std::filesystem;

        struct NormalizedLine final
        {
            std::size_t LineNumber = 0;
            std::string Text;
        };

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

        [[nodiscard]] bool
        IsStructuralBoilerplate(std::string_view normalized)
        {
            if (normalized.empty() || normalized == "#pragma once"
                || StartsWith(normalized, "#include ")
                || StartsWith(normalized, "#include<")
                || StartsWith(normalized, "#include\"")
                || StartsWith(normalized, "namespace ")
                || StartsWith(normalized, "} // namespace")
                || StartsWith(normalized, "} // end namespace"))
            {
                return true;
            }
            constexpr std::array<std::string_view, 11> kTrivialLines{
                "{",       "}",          "};",        "public:",
                "private:", "protected:", "else",      "else {",
                "} else {", "} else",     "default:",
            };
            if (std::find(kTrivialLines.begin(),
                          kTrivialLines.end(),
                          normalized)
                != kTrivialLines.end())
            {
                return true;
            }
            if (StartsWith(normalized, "//"))
            {
                const auto rest = Trimmed(normalized.substr(2));
                if (rest.empty()
                    || std::all_of(rest.begin(), rest.end(), [](char ch) {
                           return ch == '/' || ch == '-' || ch == '='
                                  || ch == '*';
                       }))
                {
                    return true;
                }
            }
            return false;
        }

        [[nodiscard]] std::vector<NormalizedLine>
        ExtractNormalizedLines(std::string_view text)
        {
            std::vector<NormalizedLine> lines;
            std::size_t lineNumber = 0;
            for (const auto &raw : SplitLines(text))
            {
                ++lineNumber;
                std::string normalized = NormalizeRewriteLine(raw);
                if (!normalized.empty())
                {
                    lines.push_back({ lineNumber, std::move(normalized) });
                }
            }
            return lines;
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
                while ((count = std::fread(buffer.data(), 1, buffer.size(), pipe))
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

    std::string
    NormalizeRewriteLine(std::string_view line)
    {
        const auto trimmed = Trimmed(line);
        std::string collapsed;
        collapsed.reserve(trimmed.size());
        bool inSpace = false;
        for (const char ch : trimmed)
        {
            if (ch == ' ' || ch == '\t')
            {
                if (!inSpace)
                {
                    collapsed.push_back(' ');
                    inSpace = true;
                }
            }
            else
            {
                collapsed.push_back(ch);
                inSpace = false;
            }
        }
        if (IsStructuralBoilerplate(collapsed))
        {
            return {};
        }
        return collapsed;
    }

    void
    CheckRewriteSimilarity(std::string_view rewrittenPath,
                           std::string_view rewrittenText,
                           std::string_view upstreamLabel,
                           std::string_view upstreamText,
                           std::size_t maxIdenticalRun,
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
        if (maxIdenticalRun == 0)
        {
            return;
        }
        const auto rewritten = ExtractNormalizedLines(rewrittenText);
        const auto upstream = ExtractNormalizedLines(upstreamText);
        const std::size_t rows = rewritten.size();
        const std::size_t cols = upstream.size();
        if (rows < maxIdenticalRun || cols < maxIdenticalRun)
        {
            return;
        }

        // Dynamic programming over matching normalized lines. Emit only
        // maximal runs (those that cannot be extended by one more line).
        std::vector<std::size_t> prev(cols + 1, 0);
        std::vector<std::size_t> curr(cols + 1, 0);
        for (std::size_t i = 0; i < rows; ++i)
        {
            std::fill(curr.begin(), curr.end(), 0);
            for (std::size_t j = 0; j < cols; ++j)
            {
                if (rewritten[i].Text != upstream[j].Text)
                {
                    continue;
                }
                const std::size_t run = prev[j] + 1;
                curr[j + 1] = run;
                const bool extends
                    = (i + 1 < rows) && (j + 1 < cols)
                      && (rewritten[i + 1].Text == upstream[j + 1].Text);
                if (!extends && run >= maxIdenticalRun)
                {
                    const auto startIdx = i + 1 - run;
                    const auto upStartIdx = j + 1 - run;
                    problems.push_back(
                        std::string{ rewrittenPath } + ":"
                        + std::to_string(rewritten[startIdx].LineNumber) + "-"
                        + std::to_string(rewritten[i].LineNumber) + " shares "
                        + std::to_string(run) + " normalized lines with "
                        + std::string{ upstreamLabel } + ":"
                        + std::to_string(upstream[upStartIdx].LineNumber) + "-"
                        + std::to_string(upstream[j].LineNumber) + " (limit "
                        + std::to_string(maxIdenticalRun - 1) + "): \""
                        + rewritten[startIdx].Text + "\"");
                }
            }
            prev.swap(curr);
        }
    }

    void
    CheckRewrites(const fs::path &root,
                  std::string_view baseRef,
                  std::size_t maxIdenticalRun,
                  Problems &problems)
    {
        const auto entries = RewrittenFiles(root, problems);
        for (const auto &entry : entries)
        {
            const auto rewrittenText
                = ReadOrReport(root / entry.Path, problems);
            if (rewrittenText.empty())
            {
                continue;
            }
            const auto upstreamText
                = GitShowFile(root, baseRef, entry.UpstreamPath);
            if (!upstreamText)
            {
                problems.push_back(
                    entry.Path + ": cannot read baseline "
                    + std::string{ baseRef } + ":" + entry.UpstreamPath
                    + " from Git (fetch tag " + std::string{ baseRef } + ")");
                continue;
            }
            const std::string label
                = std::string{ baseRef } + ":" + entry.UpstreamPath;
            CheckRewriteSimilarity(entry.Path,
                                   rewrittenText,
                                   label,
                                   *upstreamText,
                                   maxIdenticalRun,
                                   problems);
        }
    }
} // namespace Progmasoft::Catch3::Tools
