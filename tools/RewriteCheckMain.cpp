// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// bazelisk run //tools:rewrite_check [-- --base <ref>] [--max-share <n>]
// [--max-shape <n>]

#include <cstddef>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>

#include "tools/Repository.hpp"
#include "tools/RewriteCheck.hpp"

namespace
{
    [[nodiscard]] std::optional<std::size_t>
    ParsePositiveSize(std::string_view text)
    {
        if (text.empty())
        {
            return std::nullopt;
        }
        std::size_t value = 0;
        for (const char ch : text)
        {
            if (ch < '0' || ch > '9')
            {
                return std::nullopt;
            }
            const auto digit = static_cast<std::size_t>(ch - '0');
            if (value > (std::numeric_limits<std::size_t>::max() - digit) / 10)
            {
                return std::nullopt;
            }
            value = value * 10 + digit;
        }
        return value > 0 ? std::optional<std::size_t>{ value } : std::nullopt;
    }

    void
    PrintUsage()
    {
        std::cerr << "usage: bazelisk run //tools:rewrite_check [-- --base "
                     "<ref>] [--max-share <percent>] [--max-shape "
                     "<percent>]\n";
    }
} // namespace

int
main(int argc, char **argv)
{
    using namespace Progmasoft::Catch3::Tools;

    std::string baseRef{ kDefaultRewriteBaseRef };
    RewriteLimits limits;
    for (int i = 1; i < argc; ++i)
    {
        const std::string_view arg{ argv[i] };
        if (arg == "--base" && i + 1 < argc)
        {
            baseRef = argv[++i];
        }
        else if ((arg == "--max-share" || arg == "--max-shape") && i + 1 < argc)
        {
            const auto parsed = ParsePositiveSize(argv[++i]);
            if (!parsed)
            {
                PrintUsage();
                return 2;
            }
            (arg == "--max-share" ? limits.Share : limits.Shape) = *parsed;
        }
        else
        {
            PrintUsage();
            return 2;
        }
    }

    const auto root = RepositoryRoot();
    if (!root)
    {
        std::cerr << "run this tool with bazelisk run\n";
        return 2;
    }

    Problems problems;
    CheckRewrites(*root, baseRef, limits, problems);
    return Finish(problems);
}
