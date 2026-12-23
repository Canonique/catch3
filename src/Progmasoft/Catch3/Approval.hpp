// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Snapshot.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Progmasoft::Catch3 {

    /// Output format used for approval and golden master comparisons.
    enum class ApprovalFormat : unsigned char {
        kText,
        kJson,
        kXml,
        kBinary,
    };

    /// Outcome of verifying an output against a stored approved baseline file.
    enum class ApprovalStatus : unsigned char {
        kApproved,
        kMissingApproved,
        kMismatched,
        kInvalidName,
        kInvalidOptions,
        kIoError,
        kParseError,
    };

    /// Transformation applied to received text before comparing or writing
    /// `.received` files (for example masking timestamps or random IDs).
    using ApprovalScrubber = std::function<std::string( std::string )>;

    /// Options for approval verification of approved and received files.
    struct ApprovalOptions final {
        std::filesystem::path Directory;
        ApprovalFormat Format = ApprovalFormat::kText;
        /// Optional extension override (such as `.svg` or `.log`). When empty,
        /// defaults to `.txt`, `.json`, `.xml`, or `.bin` by Format.
        std::string Extension;
        bool NormalizeLineEndings = true;
        bool IgnoreKeyOrder = true;
        double NumberTolerance = 0.0;
        bool IgnoreAttributeOrder = true;
        bool IgnoreWhitespace = true;
        bool IgnoreComments = true;
        std::vector<ApprovalScrubber> Scrubbers;
    };

    /// Result of an approval check. On mismatch or missing baseline, the
    /// received output is written to ReceivedFile so `--approve` can promote it.
    struct ApprovalResult final {
        ApprovalStatus Status = ApprovalStatus::kInvalidOptions;
        std::filesystem::path ApprovedFile;
        std::filesystem::path ReceivedFile;
        std::string Message;
        SnapshotResult Comparison;

        [[nodiscard]] bool Succeeded() const noexcept;
    };

    /// One file promoted by ApproveReceivedFiles.
    struct ApprovalPromotion final {
        std::filesystem::path ReceivedFile;
        std::filesystem::path ApprovedFile;
    };

    /// Result of promoting pending `*.received.*` files under a directory.
    struct ApprovalBatchResult final {
        std::vector<ApprovalPromotion> Promoted;
        std::vector<std::string> Errors;
        bool DryRun = false;

        [[nodiscard]] bool Succeeded() const noexcept;
    };

    /// Returns a scrubber that replaces every occurrence of `target` with
    /// `replacement`. An empty `target` produces a no-op scrubber.
    [[nodiscard]] ApprovalScrubber
    ReplaceSubstringScrubber( std::string target, std::string replacement );

    /// Returns a scrubber that converts CRLF and bare CR line endings to LF.
    [[nodiscard]] ApprovalScrubber NormalizeLineEndingsScrubber();

    /// Returns a scrubber that trims trailing spaces and tabs from every line.
    [[nodiscard]] ApprovalScrubber StripTrailingWhitespaceScrubber();

    /// Verifies text, JSON, or XML output against its stored approved file.
    /// On mismatch or missing baseline, writes the matching received file
    /// atomically; on match, removes any stale received file.
    [[nodiscard]] ApprovalResult
    VerifyApproval( std::string_view name,
                    std::string_view actual,
                    const ApprovalOptions& options );

    /// Verifies binary output byte by byte against its stored approved file.
    [[nodiscard]] ApprovalResult
    VerifyBinaryApproval( std::string_view name,
                          const std::vector<std::uint8_t>& actualBytes,
                          const ApprovalOptions& options );

    /// Promotes every pending received regular file under `directory` to its
    /// matching approved baseline, matching `tests --approve`.
    [[nodiscard]] ApprovalBatchResult
    ApproveReceivedFiles( const std::filesystem::path& directory,
                          bool dryRun = false );

} // namespace Progmasoft::Catch3
