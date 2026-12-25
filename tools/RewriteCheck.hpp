// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>

#include "tools/Repository.hpp"

namespace Progmasoft::Catch3::Tools
{
    /// Catch2 3.16.1 fork-point commit on `devel` used as the default rewrite
    /// verification baseline.
    constexpr std::string_view kDefaultRewriteBaseRef
        = "02f8b5593a15cdec8558256e6f40a0c7fb5862d6";

    /// Longest run of identical normalized non-boilerplate lines allowed
    /// between a rewritten Catch3 file and its Catch2 3.16.1 counterpart.
    constexpr std::size_t kDefaultMaxIdenticalRun = 6;

    /// Normalizes a source line for rewrite comparison, returning empty text
    /// for blank lines, includes, `#pragma once`, and structural boilerplate.
    [[nodiscard]] std::string
    NormalizeRewriteLine(std::string_view line);

    /// Reports any leftover Catch2 license text or runs of at least
    /// `maxIdenticalRun` identical normalized lines shared with the upstream
    /// file.
    void
    CheckRewriteSimilarity(std::string_view rewrittenPath,
                           std::string_view rewrittenText,
                           std::string_view upstreamLabel,
                           std::string_view upstreamText,
                           std::size_t maxIdenticalRun,
                           Problems &problems);

    /// Checks every entry of `tools/rewrittenFiles.txt` against its Catch2
    /// counterpart at `baseRef` (default `v3.16.1`).
    void
    CheckRewrites(const std::filesystem::path &root,
                  std::string_view baseRef,
                  std::size_t maxIdenticalRun,
                  Problems &problems);
} // namespace Progmasoft::Catch3::Tools
