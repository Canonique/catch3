// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/SnapshotIO.hpp>
#include <Progmasoft/Catch3/Snapshot.hpp>
#include <string>

namespace Progmasoft::Catch3 {

    namespace Detail = ::Canonique::Catch3::Detail;

    namespace {

        std::string NormalizeSnapshotText( std::string_view text,
                                           bool normalizeLineEndings ) {
            if ( !normalizeLineEndings ) { return std::string( text ); }

            std::string normalized;
            normalized.reserve( text.size() );
            for ( std::size_t index = 0; index < text.size(); ++index ) {
                if ( text[index] == '\r' ) {
                    if ( index + 1 < text.size() && text[index + 1] == '\n' ) {
                        ++index;
                    }
                    normalized.push_back( '\n' );
                } else {
                    normalized.push_back( text[index] );
                }
            }
            return normalized;
        }

        void LocateDifference( SnapshotResult& result ) noexcept {
            const std::size_t commonLength =
                result.Expected.size() < result.Actual.size()
                    ? result.Expected.size()
                    : result.Actual.size();
            std::size_t index = 0;
            while ( index < commonLength &&
                    result.Expected[index] == result.Actual[index] ) {
                ++index;
            }

            result.DifferenceLine = 1;
            result.DifferenceColumn = 1;
            for ( std::size_t offset = 0; offset < index; ++offset ) {
                if ( result.Actual[offset] == '\n' ) {
                    ++result.DifferenceLine;
                    result.DifferenceColumn = 1;
                } else {
                    ++result.DifferenceColumn;
                }
            }
        }

    } // namespace

    bool SnapshotResult::Succeeded() const noexcept {
        return Status == SnapshotStatus::kMatched ||
               Status == SnapshotStatus::kCreated ||
               Status == SnapshotStatus::kUpdated;
    }

    SnapshotResult CompareSnapshot( std::string_view name,
                                    std::string_view actual,
                                    const SnapshotOptions& options ) {
        SnapshotResult result;
        if ( !Detail::IsSafeSnapshotName( name ) ) {
            result.Status = SnapshotStatus::kInvalidName;
            result.Message =
                "snapshot name must be a non-empty ASCII filename component";
            return result;
        }
        if ( options.Directory.empty() ||
             !Detail::IsValidUpdateMode( options.UpdateMode ) ) {
            result.Status = SnapshotStatus::kInvalidOptions;
            result.Message = "snapshot directory or update mode is invalid";
            return result;
        }

        result.File = options.Directory / ( std::string( name ) + ".snap" );
        result.Actual =
            NormalizeSnapshotText( actual, options.NormalizeLineEndings );

        const auto compare = [&](const std::string &stored) {
            SnapshotResult compared = result;
            compared.Expected
                = NormalizeSnapshotText(stored, options.NormalizeLineEndings);
            if (compared.Expected == compared.Actual)
            {
                compared.Status = SnapshotStatus::kMatched;
                compared.Message = "snapshot matched";
                return compared;
            }
            LocateDifference(compared);
            compared.Status = SnapshotStatus::kMismatched;
            compared.Message = "snapshot differs at line "
                               + std::to_string(compared.DifferenceLine)
                               + ", column "
                               + std::to_string(compared.DifferenceColumn);
            return compared;
        };
        SnapshotResult outcome
            = Detail::RunSnapshot(options.UpdateMode, result, compare, [&] {
                  return result.Actual;
              });
        // A missing snapshot differs from the output at its first character.
        if (outcome.Status == SnapshotStatus::kMismatched
            && outcome.DifferenceLine == 0)
        {
            LocateDifference(outcome);
        }
        return outcome;
    }

} // namespace Progmasoft::Catch3
