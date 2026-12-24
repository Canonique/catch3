// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/StructuredSnapshot.hpp>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Canonique::Catch3 {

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
    /// A received file left by an earlier run is removed first; a mismatch or
    /// missing baseline writes a new one atomically. Two test cases that use
    /// one name in one directory overwrite each other's files.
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

} // namespace Canonique::Catch3

/// Verifies text, JSON or XML output against its approved file and writes a
/// received file beside it on a mismatch.
#define CATCH3_CHECK_APPROVAL(name, actual, options)                           \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_CHECK,                                                 \
        Message,                                                               \
        ::Canonique::Catch3::VerifyApproval(name, actual, options))

/// As CATCH3_CHECK_APPROVAL, but ends the test case on failure.
#define CATCH3_REQUIRE_APPROVAL(name, actual, options)                         \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_REQUIRE,                                               \
        Message,                                                               \
        ::Canonique::Catch3::VerifyApproval(name, actual, options))

/// Verifies binary output against its approved file.
#define CATCH3_CHECK_BINARY_APPROVAL(name, actual, options)                    \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_CHECK,                                                 \
        Message,                                                               \
        ::Canonique::Catch3::VerifyBinaryApproval(name, actual, options))

/// As CATCH3_CHECK_BINARY_APPROVAL, but ends the test case on failure.
#define CATCH3_REQUIRE_BINARY_APPROVAL(name, actual, options)                  \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_REQUIRE,                                               \
        Message,                                                               \
        ::Canonique::Catch3::VerifyBinaryApproval(name, actual, options))
