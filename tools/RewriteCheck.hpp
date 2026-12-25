// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "tools/Repository.hpp"

namespace Progmasoft::Catch3::Tools
{
    /// Catch2 3.16.1 fork-point commit on `devel` used as the default rewrite
    /// verification baseline.
    constexpr std::string_view kDefaultRewriteBaseRef
        = "02f8b5593a15cdec8558256e6f40a0c7fb5862d6";

    /// How much of a rewritten file may also be in the Catch2 files that were
    /// replaced. Some always is: the public names, the messages, and idioms.
    struct RewriteLimits final
    {
        /// Percent of the tokens in sequences Catch2 has too.
        std::size_t Share = 50;
        /// The same with every name taken for the same one, in longer
        /// sequences, so that renaming hides nothing.
        std::size_t Shape = 70;
    };

    /// The tokens of C++ source. Comments, includes and `#pragma once` are
    /// left out, and so are the line breaks, so that formatting makes no
    /// difference.
    [[nodiscard]] std::vector<std::string>
    RewriteTokens(std::string_view text);

    /// Reports leftover Catch2 license text in a rewritten file, and a file
    /// that has more in common with `upstreamTexts` than `limits` allow.
    void
    CheckRewriteSimilarity(std::string_view rewrittenPath,
                           std::string_view rewrittenText,
                           const std::vector<std::string> &upstreamTexts,
                           const RewriteLimits &limits,
                           Problems &problems);

    /// Compares every file of `tools/rewrittenFiles.txt` with all Catch2 files
    /// named there, as they are at `baseRef`.
    void
    CheckRewrites(const std::filesystem::path &root,
                  std::string_view baseRef,
                  const RewriteLimits &limits,
                  Problems &problems);
} // namespace Progmasoft::Catch3::Tools
