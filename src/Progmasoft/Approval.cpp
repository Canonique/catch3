// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Approval.hpp>
#include <Progmasoft/Catch3/GoldenMaster.hpp>

#include "Runner/ApprovalPromotion.hpp"
#include "Runner/Process.hpp"
#include "SnapshotIO.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Progmasoft::Catch3 {

    namespace {

        [[nodiscard]] std::string NormalizeTextLines( std::string_view input ) {
            std::string normalized;
            normalized.reserve( input.size() );
            for ( std::size_t index = 0; index < input.size(); ++index ) {
                if ( input[index] == '\r' ) {
                    normalized.push_back( '\n' );
                    if ( index + 1 < input.size() &&
                         input[index + 1] == '\n' ) {
                        ++index;
                    }
                } else {
                    normalized.push_back( input[index] );
                }
            }
            return normalized;
        }

        [[nodiscard]] std::string
        DefaultExtensionForFormat( ApprovalFormat format ) {
            switch ( format ) {
            case ApprovalFormat::kText:
                return ".txt";
            case ApprovalFormat::kJson:
                return ".json";
            case ApprovalFormat::kXml:
                return ".xml";
            case ApprovalFormat::kBinary:
                return ".bin";
            }
            return "";
        }

        [[nodiscard]] bool
        IsValidApprovalFormat( ApprovalFormat format ) noexcept {
            switch ( format ) {
            case ApprovalFormat::kText:
            case ApprovalFormat::kJson:
            case ApprovalFormat::kXml:
            case ApprovalFormat::kBinary:
                return true;
            }
            return false;
        }

        [[nodiscard]] bool
        IsValidGoldenMasterMode( GoldenMasterMode mode ) noexcept {
            switch ( mode ) {
            case GoldenMasterMode::kVerify:
            case GoldenMasterMode::kRecordMissing:
            case GoldenMasterMode::kRecordAll:
                return true;
            }
            return false;
        }

        [[nodiscard]] std::string
        ApplyScrubbers( std::string_view input,
                        const std::vector<ApprovalScrubber>& scrubbers ) {
            std::string current( input );
            for ( const auto& scrubber : scrubbers ) {
                if ( scrubber ) {
                    current = scrubber( std::move( current ) );
                }
            }
            return current;
        }

        [[nodiscard]] std::string
        BytesToString( const std::vector<std::uint8_t>& bytes ) {
            std::string output;
            output.resize( bytes.size() );
            for ( std::size_t index = 0; index < bytes.size(); ++index ) {
                output[index] = static_cast<char>( bytes[index] );
            }
            return output;
        }

        [[nodiscard]] std::vector<std::uint8_t>
        StringToBytes( std::string_view raw ) {
            std::vector<std::uint8_t> bytes;
            bytes.reserve( raw.size() );
            for ( const char ch : raw ) {
                bytes.push_back( static_cast<std::uint8_t>(
                    static_cast<unsigned char>( ch ) ) );
            }
            return bytes;
        }

        [[nodiscard]] SnapshotResult
        CompareTextBuffers( std::string_view expectedText,
                            std::string_view actualText,
                            bool normalizeLineEndings ) {
            SnapshotResult result;
            result.Expected = normalizeLineEndings
                                  ? NormalizeTextLines( expectedText )
                                  : std::string( expectedText );
            result.Actual = normalizeLineEndings
                                ? NormalizeTextLines( actualText )
                                : std::string( actualText );
            result.ExpectedSize = result.Expected.size();
            result.ActualSize = result.Actual.size();

            if ( result.Expected == result.Actual ) {
                result.Status = SnapshotStatus::kMatched;
                result.Message = "approval text matched";
                return result;
            }

            std::size_t line = 1;
            std::size_t column = 1;
            const std::size_t limit =
                std::min( result.Expected.size(), result.Actual.size() );
            for ( std::size_t index = 0; index < limit; ++index ) {
                if ( result.Expected[index] != result.Actual[index] ) {
                    break;
                }
                if ( result.Expected[index] == '\n' ) {
                    ++line;
                    column = 1;
                } else {
                    ++column;
                }
            }
            result.Status = SnapshotStatus::kMismatched;
            result.DifferenceLine = line;
            result.DifferenceColumn = column;
            result.Message = "text mismatch at line " + std::to_string( line ) +
                             ", column " + std::to_string( column );
            return result;
        }

        [[nodiscard]] SnapshotResult
        CompareStructuredPayload( ApprovalFormat format,
                                  std::string_view expectedText,
                                  std::string_view actualText,
                                  const ApprovalOptions& options ) {
            switch ( format ) {
            case ApprovalFormat::kText:
                return CompareTextBuffers(
                    expectedText, actualText, options.NormalizeLineEndings );
            case ApprovalFormat::kJson:
                return CompareJsonStructure( expectedText,
                                             actualText,
                                             options.IgnoreKeyOrder,
                                             options.NumberTolerance );
            case ApprovalFormat::kXml:
                return CompareXmlStructure( expectedText,
                                            actualText,
                                            options.IgnoreAttributeOrder,
                                            options.IgnoreWhitespace,
                                            options.IgnoreComments );
            case ApprovalFormat::kBinary:
                return CompareBinaryData( StringToBytes( expectedText ),
                                          StringToBytes( actualText ) );
            }
            SnapshotResult invalid;
            invalid.Status = SnapshotStatus::kInvalidOptions;
            invalid.Message = "unsupported approval format";
            return invalid;
        }

        [[nodiscard]] bool
        EnsureDirectory( const std::filesystem::path& directory,
                         std::string& message ) {
            std::error_code error;
            const auto status =
                std::filesystem::symlink_status( directory, error );
            if ( !error ) {
                if ( status.type() == std::filesystem::file_type::symlink ) {
                    message = "refusing to write inside symbolic link "
                              "directory '" +
                              directory.string() + "'";
                    return false;
                }
                if ( status.type() == std::filesystem::file_type::directory ) {
                    return true;
                }
                if ( status.type() != std::filesystem::file_type::not_found ) {
                    message = "approval directory path '" + directory.string() +
                              "' is not a directory";
                    return false;
                }
            }
            error.clear();
            std::filesystem::create_directories( directory, error );
            if ( error ) {
                message = "failed to create directory '" + directory.string() +
                          "': " + error.message();
                return false;
            }
            return true;
        }

        [[nodiscard]] bool
        ValidateReceivedPath( const std::filesystem::path& receivedFile,
                              std::string& message ) {
            std::error_code error;
            const auto status =
                std::filesystem::symlink_status( receivedFile, error );
            if ( error ) {
                if ( error == std::errc::no_such_file_or_directory ) {
                    return true;
                }
                message = "failed to inspect received file '" +
                          receivedFile.string() + "': " + error.message();
                return false;
            }
            if ( status.type() == std::filesystem::file_type::not_found ) {
                return true;
            }
            if ( status.type() == std::filesystem::file_type::symlink ) {
                message = "refusing to overwrite symbolic link '" +
                          receivedFile.string() + "'";
                return false;
            }
            if ( status.type() != std::filesystem::file_type::regular ) {
                message = "received path '" + receivedFile.string() +
                          "' is not a regular file";
                return false;
            }
            return true;
        }

        void RemoveStaleReceivedFile( const std::filesystem::path& receivedFile ) {
            std::error_code error;
            const auto status =
                std::filesystem::symlink_status( receivedFile, error );
            if ( !error &&
                 status.type() == std::filesystem::file_type::regular ) {
                std::filesystem::remove( receivedFile, error );
            }
        }

        [[nodiscard]] ApprovalStatus
        MapSnapshotErrorStatus( SnapshotStatus status ) noexcept {
            switch ( status ) {
            case SnapshotStatus::kMatched:
            case SnapshotStatus::kCreated:
            case SnapshotStatus::kUpdated:
                return ApprovalStatus::kApproved;
            case SnapshotStatus::kMismatched:
                return ApprovalStatus::kMismatched;
            case SnapshotStatus::kInvalidName:
                return ApprovalStatus::kInvalidName;
            case SnapshotStatus::kInvalidOptions:
                return ApprovalStatus::kInvalidOptions;
            case SnapshotStatus::kIoError:
                return ApprovalStatus::kIoError;
            case SnapshotStatus::kParseError:
                return ApprovalStatus::kParseError;
            }
            return ApprovalStatus::kInvalidOptions;
        }

        [[nodiscard]] bool
        ResolveApprovalPaths( std::string_view name,
                              const std::filesystem::path& directory,
                              ApprovalFormat format,
                              std::string_view extensionOverride,
                              std::filesystem::path& approvedFile,
                              std::filesystem::path& receivedFile,
                              SnapshotStatus& errorStatus,
                              std::string& errorMessage ) {
            if ( !Detail::IsSafeSnapshotName( name ) ) {
                errorStatus = SnapshotStatus::kInvalidName;
                errorMessage =
                    "approval name must be a single path-safe filename segment";
                return false;
            }
            if ( directory.empty() ) {
                errorStatus = SnapshotStatus::kInvalidOptions;
                errorMessage = "approval directory cannot be empty";
                return false;
            }
            if ( !IsValidApprovalFormat( format ) ) {
                errorStatus = SnapshotStatus::kInvalidOptions;
                errorMessage = "invalid approval format";
                return false;
            }
            const std::string extension =
                extensionOverride.empty()
                    ? DefaultExtensionForFormat( format )
                    : std::string( extensionOverride );
            if ( !Detail::IsSafeSnapshotExtension( extension ) ) {
                errorStatus = SnapshotStatus::kInvalidOptions;
                errorMessage =
                    "approval extension must start with '.' and contain only "
                    "letters, digits, '.', '_' or '-'";
                return false;
            }

            std::string approvedName( name );
            approvedName.append( ".approved" );
            approvedName.append( extension );
            std::string receivedName( name );
            receivedName.append( ".received" );
            receivedName.append( extension );

            approvedFile = directory / approvedName;
            receivedFile = directory / receivedName;
            return true;
        }

        [[nodiscard]] ApprovalOptions
        ToApprovalOptions( const GoldenMasterOptions& options ) {
            ApprovalOptions approval;
            approval.Directory = options.Directory;
            approval.Format = options.Format;
            approval.Extension = options.Extension;
            approval.NormalizeLineEndings = options.NormalizeLineEndings;
            approval.IgnoreKeyOrder = options.IgnoreKeyOrder;
            approval.NumberTolerance = options.NumberTolerance;
            approval.IgnoreAttributeOrder = options.IgnoreAttributeOrder;
            approval.IgnoreWhitespace = options.IgnoreWhitespace;
            approval.IgnoreComments = options.IgnoreComments;
            approval.Scrubbers = options.Scrubbers;
            return approval;
        }

        [[nodiscard]] ApprovalResult
        VerifyApprovalCore( std::string_view name,
                            std::string_view payload,
                            const ApprovalOptions& options,
                            bool writeReceived ) {
            ApprovalResult result;
            SnapshotStatus pathStatus = SnapshotStatus::kInvalidOptions;
            std::string pathError;
            if ( !ResolveApprovalPaths( name,
                                        options.Directory,
                                        options.Format,
                                        options.Extension,
                                        result.ApprovedFile,
                                        result.ReceivedFile,
                                        pathStatus,
                                        pathError ) ) {
                result.Status = MapSnapshotErrorStatus( pathStatus );
                result.Message = std::move( pathError );
                return result;
            }

            if ( options.Format == ApprovalFormat::kJson &&
                 ( !std::isfinite( options.NumberTolerance ) ||
                   options.NumberTolerance < 0.0 ) ) {
                result.Status = ApprovalStatus::kInvalidOptions;
                result.Message =
                    "JSON approval number tolerance must be finite and "
                    "non-negative";
                return result;
            }

            std::string receivedBytes;
            if ( options.Format == ApprovalFormat::kBinary ) {
                receivedBytes.assign( payload );
            } else {
                const std::string initial =
                    ( options.Format == ApprovalFormat::kText &&
                      options.NormalizeLineEndings )
                        ? NormalizeTextLines( payload )
                        : std::string( payload );
                receivedBytes = ApplyScrubbers( initial, options.Scrubbers );
                if ( options.Format == ApprovalFormat::kText &&
                     options.NormalizeLineEndings ) {
                    receivedBytes = NormalizeTextLines( receivedBytes );
                }
            }

            if ( options.Format == ApprovalFormat::kJson ||
                 options.Format == ApprovalFormat::kXml ) {
                const auto selfCheck = CompareStructuredPayload(
                    options.Format, receivedBytes, receivedBytes, options );
                if ( selfCheck.Status == SnapshotStatus::kParseError ||
                     selfCheck.Status == SnapshotStatus::kInvalidOptions ) {
                    result.Status = MapSnapshotErrorStatus( selfCheck.Status );
                    result.Comparison = selfCheck;
                    result.Message = selfCheck.Message;
                    return result;
                }
            }

            bool approvedExists = false;
            std::string approvedContents;
            SnapshotResult ioSnapshot;
            ioSnapshot.File = result.ApprovedFile;
            if ( !Detail::InspectAndReadSnapshotFile( result.ApprovedFile,
                                                      approvedExists,
                                                      approvedContents,
                                                      ioSnapshot ) ) {
                result.Status = ApprovalStatus::kIoError;
                result.Comparison = std::move( ioSnapshot );
                result.Message = result.Comparison.Message;
                return result;
            }

            if ( !approvedExists ) {
                if ( writeReceived ) {
                    std::string receivedError;
                    if ( !EnsureDirectory( options.Directory, receivedError ) ||
                         !ValidateReceivedPath( result.ReceivedFile,
                                                receivedError ) ) {
                        result.Status = ApprovalStatus::kIoError;
                        result.Message = std::move( receivedError );
                        return result;
                    }
                    std::error_code writeError;
                    if ( !Detail::WriteSnapshotFileAtomically(
                             result.ReceivedFile,
                             receivedBytes,
                             true,
                             writeError ) ) {
                        result.Status = ApprovalStatus::kIoError;
                        result.Message =
                            "failed to write received file '" +
                            result.ReceivedFile.string() +
                            "': " + writeError.message();
                        return result;
                    }
                }
                result.Status = ApprovalStatus::kMissingApproved;
                result.Comparison.Status = SnapshotStatus::kMismatched;
                result.Comparison.File = result.ApprovedFile;
                result.Comparison.Actual = receivedBytes;
                result.Comparison.ActualSize = receivedBytes.size();
                result.Message =
                    "approved file '" + result.ApprovedFile.string() +
                    "' does not exist";
                if ( writeReceived ) {
                    result.Message +=
                        "; wrote received output to '" +
                        result.ReceivedFile.string() +
                        "' (run with --approve=" + options.Directory.string() +
                        " to accept)";
                }
                return result;
            }

            result.Comparison = CompareStructuredPayload(
                options.Format, approvedContents, receivedBytes, options );
            result.Comparison.File = result.ApprovedFile;

            if ( result.Comparison.Succeeded() ) {
                RemoveStaleReceivedFile( result.ReceivedFile );
                result.Status = ApprovalStatus::kApproved;
                result.Message = "approval matched '" +
                                 result.ApprovedFile.string() + "'";
                return result;
            }

            if ( result.Comparison.Status == SnapshotStatus::kParseError ) {
                result.Status = ApprovalStatus::kParseError;
                result.Message = result.Comparison.Message;
                return result;
            }

            if ( writeReceived ) {
                std::string receivedError;
                if ( !EnsureDirectory( options.Directory, receivedError ) ||
                     !ValidateReceivedPath( result.ReceivedFile,
                                            receivedError ) ) {
                    result.Status = ApprovalStatus::kIoError;
                    result.Message = std::move( receivedError );
                    return result;
                }
                std::error_code writeError;
                if ( !Detail::WriteSnapshotFileAtomically(
                         result.ReceivedFile,
                         receivedBytes,
                         true,
                         writeError ) ) {
                    result.Status = ApprovalStatus::kIoError;
                    result.Message =
                        "failed to write received file '" +
                        result.ReceivedFile.string() +
                        "': " + writeError.message();
                    return result;
                }
            }

            result.Status = ApprovalStatus::kMismatched;
            result.Message =
                "approval mismatch for '" + result.ApprovedFile.string() +
                "': " + result.Comparison.Message;
            if ( writeReceived ) {
                result.Message +=
                    "; wrote received output to '" +
                    result.ReceivedFile.string() +
                    "' (run with --approve=" + options.Directory.string() +
                    " to accept)";
            }
            return result;
        }

        [[nodiscard]] GoldenMasterCaseResult
        EvaluateGoldenMasterCore( std::string_view name,
                                  std::string_view payload,
                                  const GoldenMasterOptions& options ) {
            GoldenMasterCaseResult outcome;
            outcome.Name = std::string( name );

            if ( !IsValidGoldenMasterMode( options.Mode ) ) {
                outcome.Status = SnapshotStatus::kInvalidOptions;
                outcome.Message = "invalid golden master mode";
                return outcome;
            }

            const ApprovalOptions approvalOptions = ToApprovalOptions( options );
            if ( options.Mode == GoldenMasterMode::kVerify ) {
                const ApprovalResult approval = VerifyApprovalCore(
                    name,
                    payload,
                    approvalOptions,
                    options.WriteReceivedOnMismatch );
                outcome.File = approval.ApprovedFile;
                outcome.ReceivedFile = approval.ReceivedFile;
                outcome.Message = approval.Message;
                switch ( approval.Status ) {
                case ApprovalStatus::kApproved:
                    outcome.Status = SnapshotStatus::kMatched;
                    break;
                case ApprovalStatus::kMissingApproved:
                case ApprovalStatus::kMismatched:
                    outcome.Status = SnapshotStatus::kMismatched;
                    break;
                case ApprovalStatus::kInvalidName:
                    outcome.Status = SnapshotStatus::kInvalidName;
                    break;
                case ApprovalStatus::kInvalidOptions:
                    outcome.Status = SnapshotStatus::kInvalidOptions;
                    break;
                case ApprovalStatus::kIoError:
                    outcome.Status = SnapshotStatus::kIoError;
                    break;
                case ApprovalStatus::kParseError:
                    outcome.Status = SnapshotStatus::kParseError;
                    break;
                }
                return outcome;
            }

            SnapshotStatus pathStatus = SnapshotStatus::kInvalidOptions;
            std::string pathError;
            if ( !ResolveApprovalPaths( name,
                                        options.Directory,
                                        options.Format,
                                        options.Extension,
                                        outcome.File,
                                        outcome.ReceivedFile,
                                        pathStatus,
                                        pathError ) ) {
                outcome.Status = pathStatus;
                outcome.Message = std::move( pathError );
                return outcome;
            }

            if ( options.Format == ApprovalFormat::kJson &&
                 ( !std::isfinite( options.NumberTolerance ) ||
                   options.NumberTolerance < 0.0 ) ) {
                outcome.Status = SnapshotStatus::kInvalidOptions;
                outcome.Message =
                    "JSON golden master number tolerance must be finite and "
                    "non-negative";
                return outcome;
            }

            std::string prepared;
            if ( options.Format == ApprovalFormat::kBinary ) {
                prepared.assign( payload );
            } else {
                const std::string initial =
                    ( options.Format == ApprovalFormat::kText &&
                      options.NormalizeLineEndings )
                        ? NormalizeTextLines( payload )
                        : std::string( payload );
                prepared = ApplyScrubbers( initial, options.Scrubbers );
                if ( options.Format == ApprovalFormat::kText &&
                     options.NormalizeLineEndings ) {
                    prepared = NormalizeTextLines( prepared );
                }
            }

            if ( options.Format == ApprovalFormat::kJson ||
                 options.Format == ApprovalFormat::kXml ) {
                const auto selfCheck = CompareStructuredPayload(
                    options.Format, prepared, prepared, approvalOptions );
                if ( selfCheck.Status == SnapshotStatus::kParseError ||
                     selfCheck.Status == SnapshotStatus::kInvalidOptions ) {
                    outcome.Status = selfCheck.Status;
                    outcome.Message = selfCheck.Message;
                    return outcome;
                }
            }

            bool exists = false;
            std::string existingContents;
            SnapshotResult ioSnapshot;
            ioSnapshot.File = outcome.File;
            if ( !Detail::InspectAndReadSnapshotFile(
                     outcome.File, exists, existingContents, ioSnapshot ) ) {
                outcome.Status = SnapshotStatus::kIoError;
                outcome.Message = ioSnapshot.Message;
                return outcome;
            }

            if ( !exists ) {
                std::string dirError;
                if ( !EnsureDirectory( options.Directory, dirError ) ) {
                    outcome.Status = SnapshotStatus::kIoError;
                    outcome.Message = std::move( dirError );
                    return outcome;
                }
                std::error_code writeError;
                if ( !Detail::WriteSnapshotFileAtomically(
                         outcome.File, prepared, false, writeError ) ) {
                    outcome.Status = SnapshotStatus::kIoError;
                    outcome.Message =
                        "failed to record golden master '" +
                        outcome.File.string() + "': " + writeError.message();
                    return outcome;
                }
                RemoveStaleReceivedFile( outcome.ReceivedFile );
                outcome.Status = SnapshotStatus::kCreated;
                outcome.Message =
                    "recorded golden master '" + outcome.File.string() + "'";
                return outcome;
            }

            const SnapshotResult comparison = CompareStructuredPayload(
                options.Format, existingContents, prepared, approvalOptions );
            if ( comparison.Succeeded() ) {
                RemoveStaleReceivedFile( outcome.ReceivedFile );
                outcome.Status = SnapshotStatus::kMatched;
                outcome.Message =
                    "golden master matched '" + outcome.File.string() + "'";
                return outcome;
            }

            if ( options.Mode == GoldenMasterMode::kRecordAll ) {
                std::error_code writeError;
                if ( !Detail::WriteSnapshotFileAtomically(
                         outcome.File, prepared, true, writeError ) ) {
                    outcome.Status = SnapshotStatus::kIoError;
                    outcome.Message =
                        "failed to update golden master '" +
                        outcome.File.string() + "': " + writeError.message();
                    return outcome;
                }
                RemoveStaleReceivedFile( outcome.ReceivedFile );
                outcome.Status = SnapshotStatus::kUpdated;
                outcome.Message =
                    "updated golden master '" + outcome.File.string() + "'";
                return outcome;
            }

            // kRecordMissing with an existing baseline behaves like verify.
            if ( comparison.Status == SnapshotStatus::kParseError ) {
                outcome.Status = SnapshotStatus::kParseError;
                outcome.Message = comparison.Message;
                return outcome;
            }
            if ( options.WriteReceivedOnMismatch ) {
                std::string receivedError;
                if ( !EnsureDirectory( options.Directory, receivedError ) ||
                     !ValidateReceivedPath( outcome.ReceivedFile,
                                            receivedError ) ) {
                    outcome.Status = SnapshotStatus::kIoError;
                    outcome.Message = std::move( receivedError );
                    return outcome;
                }
                std::error_code writeError;
                if ( !Detail::WriteSnapshotFileAtomically(
                         outcome.ReceivedFile, prepared, true, writeError ) ) {
                    outcome.Status = SnapshotStatus::kIoError;
                    outcome.Message =
                        "failed to write received file '" +
                        outcome.ReceivedFile.string() +
                        "': " + writeError.message();
                    return outcome;
                }
            }
            outcome.Status = SnapshotStatus::kMismatched;
            outcome.Message =
                "golden master drift for '" + outcome.File.string() +
                "': " + comparison.Message;
            return outcome;
        }

    } // namespace

    bool ApprovalResult::Succeeded() const noexcept {
        return Status == ApprovalStatus::kApproved;
    }

    bool ApprovalBatchResult::Succeeded() const noexcept {
        return Errors.empty();
    }

    ApprovalScrubber ReplaceSubstringScrubber( std::string target,
                                               std::string replacement ) {
        return [target = std::move( target ),
                replacement = std::move( replacement )]( std::string value ) {
            if ( target.empty() ) {
                return value;
            }
            std::string output;
            output.reserve( value.size() );
            std::size_t cursor = 0;
            while ( cursor < value.size() ) {
                const std::size_t found = value.find( target, cursor );
                if ( found == std::string::npos ) {
                    output.append( value, cursor );
                    break;
                }
                output.append( value, cursor, found - cursor );
                output.append( replacement );
                cursor = found + target.size();
            }
            return output;
        };
    }

    ApprovalScrubber NormalizeLineEndingsScrubber() {
        return []( const std::string& value ) {
            return NormalizeTextLines( value );
        };
    }

    ApprovalScrubber StripTrailingWhitespaceScrubber() {
        return []( std::string value ) {
            std::string output;
            output.reserve( value.size() );
            std::size_t start = 0;
            while ( start <= value.size() ) {
                const std::size_t newline = value.find( '\n', start );
                const std::size_t lineEnd =
                    newline == std::string::npos ? value.size() : newline;
                const bool hasCr =
                    lineEnd > start && value[lineEnd - 1] == '\r';
                std::size_t trimmedEnd = hasCr ? lineEnd - 1 : lineEnd;
                while ( trimmedEnd > start &&
                        ( value[trimmedEnd - 1] == ' ' ||
                          value[trimmedEnd - 1] == '\t' ) ) {
                    --trimmedEnd;
                }
                output.append( value, start, trimmedEnd - start );
                if ( hasCr ) {
                    output.push_back( '\r' );
                }
                if ( newline == std::string::npos ) {
                    break;
                }
                output.push_back( '\n' );
                start = newline + 1;
            }
            return output;
        };
    }

    ApprovalResult VerifyApproval( std::string_view name,
                                   std::string_view actual,
                                   const ApprovalOptions& options ) {
        if ( options.Format == ApprovalFormat::kBinary ) {
            ApprovalResult invalid;
            invalid.Status = ApprovalStatus::kInvalidOptions;
            invalid.Message =
                "use VerifyBinaryApproval for ApprovalFormat::kBinary";
            return invalid;
        }
        return VerifyApprovalCore( name, actual, options, true );
    }

    ApprovalResult
    VerifyBinaryApproval( std::string_view name,
                          const std::vector<std::uint8_t>& actualBytes,
                          const ApprovalOptions& options ) {
        ApprovalOptions binaryOptions = options;
        binaryOptions.Format = ApprovalFormat::kBinary;
        const std::string raw = BytesToString( actualBytes );
        return VerifyApprovalCore( name, raw, binaryOptions, true );
    }

    ApprovalBatchResult
    ApproveReceivedFiles( const std::filesystem::path& directory, bool dryRun ) {
        auto runnerResult = Runner::ApproveReceivedFiles( directory, dryRun );
        ApprovalBatchResult result;
        result.DryRun = runnerResult.dryRun;
        result.Promoted.reserve( runnerResult.promoted.size() );
        for ( auto& entry : runnerResult.promoted ) {
            result.Promoted.push_back(
                { std::move( entry.received ), std::move( entry.approved ) } );
        }
        result.Errors.reserve( runnerResult.errors.size() );
        for ( auto& err : runnerResult.errors ) {
            result.Errors.push_back( std::move( err.message ) );
        }
        return result;
    }

    GoldenMasterMode
    GoldenMasterModeFromEnvironment( const char* variableName ) {
        if ( variableName == nullptr || variableName[0] == '\0' ) {
            return GoldenMasterMode::kVerify;
        }
        std::string value = Runner::ReadEnvironment( variableName );
        std::transform( value.begin(), value.end(), value.begin(), []( char ch ) {
            return static_cast<char>(
                std::tolower( static_cast<unsigned char>( ch ) ) );
        } );
        if ( value == "all" || value == "1" || value == "true" ||
             value == "yes" ) {
            return GoldenMasterMode::kRecordAll;
        }
        if ( value == "missing" || value == "create" ) {
            return GoldenMasterMode::kRecordMissing;
        }
        return GoldenMasterMode::kVerify;
    }

    bool GoldenMasterCaseResult::Succeeded() const noexcept {
        return Status == SnapshotStatus::kMatched ||
               Status == SnapshotStatus::kCreated ||
               Status == SnapshotStatus::kUpdated;
    }

    bool GoldenMasterResult::Succeeded() const noexcept {
        return Mismatched == 0 && Errors == 0;
    }

    std::string GoldenMasterResult::Describe() const {
        std::ostringstream out;
        out << "golden master: " << Total << " case(s), " << Matched
            << " matched, " << Recorded << " recorded, " << Mismatched
            << " mismatched, " << Errors << " error(s)";
        for ( const auto& item : Cases ) {
            if ( !item.Succeeded() ) {
                out << "\n  - " << item.Name << ": " << item.Message;
            }
        }
        return out.str();
    }

    namespace Detail {

        GoldenMasterCaseResult
        EvaluateGoldenMasterCase( std::string_view name,
                                  std::string_view actual,
                                  const GoldenMasterOptions& options ) {
            if ( options.Format == ApprovalFormat::kBinary ) {
                GoldenMasterCaseResult invalid;
                invalid.Name = std::string( name );
                invalid.Status = SnapshotStatus::kInvalidOptions;
                invalid.Message =
                    "binary golden master producer must return "
                    "std::vector<std::uint8_t>";
                return invalid;
            }
            return EvaluateGoldenMasterCore( name, actual, options );
        }

        GoldenMasterCaseResult
        EvaluateBinaryGoldenMasterCase(
            std::string_view name,
            const std::vector<std::uint8_t>& actualBytes,
            const GoldenMasterOptions& options ) {
            GoldenMasterOptions binaryOptions = options;
            binaryOptions.Format = ApprovalFormat::kBinary;
            const std::string raw = BytesToString( actualBytes );
            return EvaluateGoldenMasterCore( name, raw, binaryOptions );
        }

        void RecordGoldenMasterOutcome( GoldenMasterResult& result,
                                        GoldenMasterCaseResult outcome ) {
            ++result.Total;
            switch ( outcome.Status ) {
            case SnapshotStatus::kMatched:
                ++result.Matched;
                break;
            case SnapshotStatus::kCreated:
            case SnapshotStatus::kUpdated:
                ++result.Recorded;
                break;
            case SnapshotStatus::kMismatched:
                ++result.Mismatched;
                break;
            case SnapshotStatus::kInvalidName:
            case SnapshotStatus::kInvalidOptions:
            case SnapshotStatus::kIoError:
            case SnapshotStatus::kParseError:
                ++result.Errors;
                break;
            }
            result.Cases.push_back( std::move( outcome ) );
        }

    } // namespace Detail

} // namespace Progmasoft::Catch3
