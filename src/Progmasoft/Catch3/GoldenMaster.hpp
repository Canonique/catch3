// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Approval.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace Progmasoft::Catch3 {

    /// Controls whether Golden Master runs verify baselines or record them.
    enum class GoldenMasterMode : unsigned char {
        kVerify,
        kRecordMissing,
        kRecordAll,
    };

    /// Reads GoldenMasterMode from an environment variable (`all`/`1`/`true`
    /// records every case, `missing` records missing baselines, anything else
    /// verifies).
    [[nodiscard]] GoldenMasterMode
    GoldenMasterModeFromEnvironment(
        const char* variableName = "CATCH3_UPDATE_GOLDEN" );

    /// Options for batch golden master verification. Baselines are stored as
    /// `<Directory>/<case>.approved.<ext>`, so drifted `.received` outputs can
    /// be promoted with `--approve=<Directory>`.
    struct GoldenMasterOptions final {
        std::filesystem::path Directory;
        ApprovalFormat Format = ApprovalFormat::kText;
        GoldenMasterMode Mode = GoldenMasterMode::kVerify;
        std::string Extension;
        bool NormalizeLineEndings = true;
        bool IgnoreKeyOrder = true;
        double NumberTolerance = 0.0;
        bool IgnoreAttributeOrder = true;
        bool IgnoreWhitespace = true;
        bool IgnoreComments = true;
        bool WriteReceivedOnMismatch = true;
        std::vector<ApprovalScrubber> Scrubbers;
    };

    /// One named input passed to VerifyGoldenMaster.
    template <typename Input>
    struct GoldenMasterCase final {
        std::string Name;
        Input Value{};
    };

    /// Result of evaluating a single golden master input case.
    struct GoldenMasterCaseResult final {
        std::string Name;
        SnapshotStatus Status = SnapshotStatus::kInvalidOptions;
        std::filesystem::path File;
        std::filesystem::path ReceivedFile;
        std::string Message;

        [[nodiscard]] bool Succeeded() const noexcept;
    };

    /// Aggregate result of a golden master batch run.
    struct GoldenMasterResult final {
        std::size_t Total = 0;
        std::size_t Matched = 0;
        std::size_t Recorded = 0;
        std::size_t Mismatched = 0;
        std::size_t Errors = 0;
        std::vector<GoldenMasterCaseResult> Cases;

        [[nodiscard]] bool Succeeded() const noexcept;
        [[nodiscard]] std::string Describe() const;
    };

    namespace Detail {

        [[nodiscard]] GoldenMasterCaseResult
        EvaluateGoldenMasterCase( std::string_view name,
                                  std::string_view actual,
                                  const GoldenMasterOptions& options );

        [[nodiscard]] GoldenMasterCaseResult
        EvaluateBinaryGoldenMasterCase(
            std::string_view name,
            const std::vector<std::uint8_t>& actualBytes,
            const GoldenMasterOptions& options );

        void RecordGoldenMasterOutcome( GoldenMasterResult& result,
                                        GoldenMasterCaseResult outcome );

    } // namespace Detail

    /// Runs `producer` over every named case in `cases` and compares or records
    /// each output against its stored baseline in `options.Directory`.
    template <typename Input, typename Producer>
    [[nodiscard]] GoldenMasterResult
    VerifyGoldenMaster( const std::vector<GoldenMasterCase<Input>>& cases,
                        Producer&& producer,
                        const GoldenMasterOptions& options ) {
        GoldenMasterResult result;
        result.Cases.reserve( cases.size() );
        std::set<std::string> seenNames;

        for ( const auto& item : cases ) {
            if ( !seenNames.insert( item.Name ).second ) {
                GoldenMasterCaseResult duplicate;
                duplicate.Name = item.Name;
                duplicate.Status = SnapshotStatus::kInvalidName;
                duplicate.Message =
                    "duplicate golden master case name '" + item.Name + "'";
                Detail::RecordGoldenMasterOutcome( result,
                                                   std::move( duplicate ) );
                continue;
            }

            using RawOutput = decltype( producer( item.Value ) );
            using Output = std::decay_t<RawOutput>;
            if constexpr ( std::is_same_v<Output, std::vector<std::uint8_t>> ) {
                const std::vector<std::uint8_t> bytes = producer( item.Value );
                Detail::RecordGoldenMasterOutcome(
                    result,
                    Detail::EvaluateBinaryGoldenMasterCase(
                        item.Name, bytes, options ) );
            } else {
                const std::string produced( producer( item.Value ) );
                Detail::RecordGoldenMasterOutcome(
                    result,
                    Detail::EvaluateGoldenMasterCase(
                        item.Name, produced, options ) );
            }
        }
        return result;
    }

} // namespace Progmasoft::Catch3
