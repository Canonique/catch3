// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/Approval.hpp>
#include <Canonique/Catch3/GoldenMaster.hpp>
#include <Progmasoft/Runner/Process.hpp>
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

#include "Runner/ApprovalPromotion.hpp"
#include "SnapshotIO.hpp"

namespace Canonique::Catch3
{

    namespace
    {

        [[nodiscard]] std::string
        NormalizeTextLines(std::string_view input)
        {
            std::string normalized;
            normalized.reserve(input.size());
            for (std::size_t index = 0; index < input.size(); ++index)
            {
                if (input[index] == '\r')
                {
                    normalized.push_back('\n');
                    if (index + 1 < input.size() && input[index + 1] == '\n')
                    {
                        ++index;
                    }
                }
                else
                {
                    normalized.push_back(input[index]);
                }
            }
            return normalized;
        }

        [[nodiscard]] std::string
        DefaultExtensionForFormat(ApprovalFormat format)
        {
            switch (format)
            {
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
        IsValidApprovalFormat(ApprovalFormat format) noexcept
        {
            switch (format)
            {
                case ApprovalFormat::kText:
                case ApprovalFormat::kJson:
                case ApprovalFormat::kXml:
                case ApprovalFormat::kBinary:
                    return true;
            }
            return false;
        }

        [[nodiscard]] bool
        IsValidGoldenMasterMode(GoldenMasterMode mode) noexcept
        {
            switch (mode)
            {
                case GoldenMasterMode::kVerify:
                case GoldenMasterMode::kRecordMissing:
                case GoldenMasterMode::kRecordAll:
                    return true;
            }
            return false;
        }

        [[nodiscard]] std::string
        ApplyScrubbers(std::string_view input,
                       const std::vector<ApprovalScrubber> &scrubbers)
        {
            std::string current(input);
            for (const auto &scrubber : scrubbers)
            {
                if (scrubber)
                {
                    current = scrubber(std::move(current));
                }
            }
            return current;
        }

        [[nodiscard]] std::string
        BytesToString(const std::vector<std::uint8_t> &bytes)
        {
            std::string output;
            output.resize(bytes.size());
            for (std::size_t index = 0; index < bytes.size(); ++index)
            {
                output[index] = static_cast<char>(bytes[index]);
            }
            return output;
        }

        [[nodiscard]] std::vector<std::uint8_t>
        StringToBytes(std::string_view raw)
        {
            std::vector<std::uint8_t> bytes;
            bytes.reserve(raw.size());
            for (const char ch : raw)
            {
                bytes.push_back(
                    static_cast<std::uint8_t>(static_cast<unsigned char>(ch)));
            }
            return bytes;
        }

        [[nodiscard]] SnapshotResult
        CompareTextBuffers(std::string_view expectedText,
                           std::string_view actualText,
                           bool normalizeLineEndings)
        {
            SnapshotResult result;
            result.Expected = normalizeLineEndings
                                  ? NormalizeTextLines(expectedText)
                                  : std::string(expectedText);
            result.Actual = normalizeLineEndings
                                ? NormalizeTextLines(actualText)
                                : std::string(actualText);
            result.ExpectedSize = result.Expected.size();
            result.ActualSize = result.Actual.size();

            if (result.Expected == result.Actual)
            {
                result.Status = SnapshotStatus::kMatched;
                result.Message = "approval text matched";
                return result;
            }

            std::size_t line = 1;
            std::size_t column = 1;
            const std::size_t limit
                = std::min(result.Expected.size(), result.Actual.size());
            for (std::size_t index = 0; index < limit; ++index)
            {
                if (result.Expected[index] != result.Actual[index])
                {
                    break;
                }
                if (result.Expected[index] == '\n')
                {
                    ++line;
                    column = 1;
                }
                else
                {
                    ++column;
                }
            }
            result.Status = SnapshotStatus::kMismatched;
            result.DifferenceLine = line;
            result.DifferenceColumn = column;
            result.Message = "text mismatch at line " + std::to_string(line)
                             + ", column " + std::to_string(column);
            return result;
        }

        [[nodiscard]] SnapshotResult
        CompareStructuredPayload(ApprovalFormat format,
                                 std::string_view expectedText,
                                 std::string_view actualText,
                                 const ApprovalOptions &options)
        {
            switch (format)
            {
                case ApprovalFormat::kText:
                    return CompareTextBuffers(expectedText,
                                              actualText,
                                              options.NormalizeLineEndings);
                case ApprovalFormat::kJson:
                    return CompareJsonStructure(expectedText,
                                                actualText,
                                                options.IgnoreKeyOrder,
                                                options.NumberTolerance);
                case ApprovalFormat::kXml:
                    return CompareXmlStructure(expectedText,
                                               actualText,
                                               options.IgnoreAttributeOrder,
                                               options.IgnoreWhitespace,
                                               options.IgnoreComments);
                case ApprovalFormat::kBinary:
                    return CompareBinaryData(StringToBytes(expectedText),
                                             StringToBytes(actualText));
            }
            SnapshotResult invalid;
            invalid.Status = SnapshotStatus::kInvalidOptions;
            invalid.Message = "unsupported approval format";
            return invalid;
        }

        [[nodiscard]] bool
        EnsureDirectory(const std::filesystem::path &directory,
                        std::string &message)
        {
            std::error_code error;
            const auto status
                = std::filesystem::symlink_status(directory, error);
            if (std::filesystem::is_symlink(status))
            {
                message = "refusing to write inside symbolic link directory '"
                          + Detail::PathText(directory) + "'";
                return false;
            }
            std::filesystem::create_directories(directory, error);
            if (error || !std::filesystem::is_directory(directory, error))
            {
                message = "approval directory '" + Detail::PathText(directory)
                          + "' cannot be used: "
                          + (error ? error.message() : "not a directory");
                return false;
            }
            return true;
        }

        /// Removes a received file an earlier run left, which `--approve`
        /// would otherwise promote. Anything that is not a regular file stays
        /// and is refused when this run has to write there.
        [[nodiscard]] bool
        DiscardReceived(const std::filesystem::path &receivedFile,
                        std::string &message)
        {
            std::error_code error;
            const auto status
                = std::filesystem::symlink_status(receivedFile, error);
            if (std::filesystem::is_regular_file(status)
                && !std::filesystem::remove(receivedFile, error) && error)
            {
                message = "failed to remove the stale received file '"
                          + Detail::PathText(receivedFile)
                          + "': " + error.message();
                return false;
            }
            return true;
        }

        [[nodiscard]] bool
        WriteReceived(const std::filesystem::path &receivedFile,
                      std::string_view contents,
                      std::string &message)
        {
            if (!EnsureDirectory(receivedFile.parent_path(), message))
            {
                return false;
            }
            std::error_code error;
            const auto status
                = std::filesystem::symlink_status(receivedFile, error);
            if (std::filesystem::exists(status)
                && !std::filesystem::is_regular_file(status))
            {
                message = "refusing to overwrite '"
                          + Detail::PathText(receivedFile)
                          + "', which is not a regular file";
                return false;
            }
            if (!Detail::WriteSnapshotFile(receivedFile, contents, true, error))
            {
                message = "failed to write received file '"
                          + Detail::PathText(receivedFile)
                          + "': " + error.message();
                return false;
            }
            return true;
        }

        [[nodiscard]] ApprovalStatus
        MapSnapshotErrorStatus(SnapshotStatus status) noexcept
        {
            switch (status)
            {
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
        ResolveApprovalPaths(std::string_view name,
                             const std::filesystem::path &directory,
                             ApprovalFormat format,
                             std::string_view extensionOverride,
                             std::filesystem::path &approvedFile,
                             std::filesystem::path &receivedFile,
                             SnapshotStatus &errorStatus,
                             std::string &errorMessage)
        {
            if (!Detail::IsSafeSnapshotName(name))
            {
                errorStatus = SnapshotStatus::kInvalidName;
                errorMessage = "approval name must be a single path-safe "
                               "filename segment";
                return false;
            }
            if (directory.empty())
            {
                errorStatus = SnapshotStatus::kInvalidOptions;
                errorMessage = "approval directory cannot be empty";
                return false;
            }
            if (!IsValidApprovalFormat(format))
            {
                errorStatus = SnapshotStatus::kInvalidOptions;
                errorMessage = "invalid approval format";
                return false;
            }
            const std::string extension
                = extensionOverride.empty() ? DefaultExtensionForFormat(format)
                                            : std::string(extensionOverride);
            // `name.approved<ext>` has to map back from `name.received<ext>`.
            if (!Detail::IsSafeSnapshotExtension(extension)
                || (extension + ".").find(".received.") != std::string::npos)
            {
                errorStatus = SnapshotStatus::kInvalidOptions;
                errorMessage
                    = "approval extension must start with '.', contain only "
                      "letters, digits, '.', '_' or '-' and no part named "
                      "'received'";
                return false;
            }

            std::string approvedName(name);
            approvedName.append(".approved");
            approvedName.append(extension);
            std::string receivedName(name);
            receivedName.append(".received");
            receivedName.append(extension);

            approvedFile = directory / approvedName;
            receivedFile = directory / receivedName;
            return true;
        }

        [[nodiscard]] ApprovalOptions
        ToApprovalOptions(const GoldenMasterOptions &options)
        {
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
        Failed(ApprovalResult result,
               SnapshotStatus status,
               std::string message)
        {
            result.Status = MapSnapshotErrorStatus(status);
            result.Comparison.Status = status;
            result.Message = std::move(message);
            return result;
        }

        /// The received bytes of `payload`, or why it cannot be compared.
        [[nodiscard]] SnapshotResult
        PreparePayload(std::string_view payload,
                       const ApprovalOptions &options,
                       std::string &prepared)
        {
            SnapshotResult problem;
            problem.Status = SnapshotStatus::kMatched;
            if (options.Format == ApprovalFormat::kJson
                && (!std::isfinite(options.NumberTolerance)
                    || options.NumberTolerance < 0.0))
            {
                problem.Status = SnapshotStatus::kInvalidOptions;
                problem.Message
                    = "JSON approval number tolerance must be finite and "
                      "non-negative";
                return problem;
            }
            if (options.Format == ApprovalFormat::kBinary)
            {
                prepared.assign(payload);
                return problem;
            }
            const bool normalize = options.Format == ApprovalFormat::kText
                                   && options.NormalizeLineEndings;
            prepared = ApplyScrubbers(normalize ? NormalizeTextLines(payload)
                                                : std::string(payload),
                                      options.Scrubbers);
            if (normalize)
            {
                prepared = NormalizeTextLines(prepared);
            }
            if (options.Format == ApprovalFormat::kText)
            {
                return problem;
            }
            auto selfCheck = CompareStructuredPayload(options.Format,
                                                      prepared,
                                                      prepared,
                                                      options);
            return selfCheck.Status == SnapshotStatus::kMatched ? problem
                                                                : selfCheck;
        }

        /// The one path of approval and golden master checks. With
        /// kCreateMissing a missing approved file is recorded, with kAlways
        /// every one that differs in a byte is. Comparison.Status tells which
        /// happened.
        [[nodiscard]] ApprovalResult
        VerifyCore(std::string_view name,
                   std::string_view payload,
                   const ApprovalOptions &options,
                   SnapshotUpdateMode record,
                   bool writeReceived)
        {
            ApprovalResult result;
            SnapshotStatus pathStatus = SnapshotStatus::kInvalidOptions;
            std::string message;
            if (!ResolveApprovalPaths(name,
                                      options.Directory,
                                      options.Format,
                                      options.Extension,
                                      result.ApprovedFile,
                                      result.ReceivedFile,
                                      pathStatus,
                                      message))
            {
                return Failed(std::move(result),
                              pathStatus,
                              std::move(message));
            }
            // Before anything that can fail, so that no older output stays.
            if (!DiscardReceived(result.ReceivedFile, message))
            {
                return Failed(std::move(result),
                              SnapshotStatus::kIoError,
                              std::move(message));
            }

            std::string prepared;
            auto problem = PreparePayload(payload, options, prepared);
            if (problem.Status != SnapshotStatus::kMatched)
            {
                return Failed(std::move(result),
                              problem.Status,
                              std::move(problem.Message));
            }

            const std::string approved
                = "'" + Detail::PathText(result.ApprovedFile) + "'";
            SnapshotResult comparison;
            comparison.File = result.ApprovedFile;
            comparison.Actual = prepared;
            comparison.ActualSize = prepared.size();
            if (record == SnapshotUpdateMode::kNever)
            {
                bool exists = false;
                std::string stored;
                if (Detail::InspectAndReadSnapshotFile(result.ApprovedFile,
                                                       exists,
                                                       stored,
                                                       comparison))
                {
                    if (exists)
                    {
                        comparison = CompareStructuredPayload(options.Format,
                                                              stored,
                                                              prepared,
                                                              options);
                        comparison.File = result.ApprovedFile;
                    }
                    else
                    {
                        comparison.Status = SnapshotStatus::kMismatched;
                        comparison.Message
                            = "approved file " + approved + " does not exist";
                    }
                }
                result.Status = exists
                                    ? MapSnapshotErrorStatus(comparison.Status)
                                    : ApprovalStatus::kMissingApproved;
                if (comparison.Status == SnapshotStatus::kIoError)
                {
                    result.Status = ApprovalStatus::kIoError;
                }
            }
            else
            {
                comparison = Detail::RunSnapshot(
                    record,
                    std::move(comparison),
                    [&](const std::string &stored) {
                        if (record != SnapshotUpdateMode::kAlways)
                        {
                            return CompareStructuredPayload(options.Format,
                                                            stored,
                                                            prepared,
                                                            options);
                        }
                        // Recording all rewrites a file that only compares
                        // equal, so that it holds the output of this run.
                        SnapshotResult bytes;
                        bytes.Status = stored == prepared
                                           ? SnapshotStatus::kMatched
                                           : SnapshotStatus::kMismatched;
                        return bytes;
                    },
                    [&] {
                        return prepared;
                    });
                result.Status = MapSnapshotErrorStatus(comparison.Status);
            }
            result.Comparison = std::move(comparison);

            if (result.Status == ApprovalStatus::kApproved)
            {
                result.Message = "approval matched " + approved;
                return result;
            }
            if (result.Status == ApprovalStatus::kMissingApproved)
            {
                result.Message = result.Comparison.Message;
            }
            else if (result.Status == ApprovalStatus::kMismatched)
            {
                result.Message = "approval mismatch for " + approved + ": "
                                 + result.Comparison.Message;
            }
            else
            {
                result.Message = result.Comparison.Message;
                return result;
            }
            if (writeReceived)
            {
                if (!WriteReceived(result.ReceivedFile, prepared, message))
                {
                    return Failed(std::move(result),
                                  SnapshotStatus::kIoError,
                                  std::move(message));
                }
                result.Message += "; wrote received output to '"
                                  + Detail::PathText(result.ReceivedFile)
                                  + "' (run with --approve="
                                  + Detail::PathText(options.Directory)
                                  + " to accept)";
            }
            return result;
        }

        [[nodiscard]] GoldenMasterCaseResult
        EvaluateGoldenMasterCore(std::string_view name,
                                 std::string_view payload,
                                 const GoldenMasterOptions &options)
        {
            GoldenMasterCaseResult outcome;
            outcome.Name = std::string(name);

            if (!IsValidGoldenMasterMode(options.Mode))
            {
                outcome.Status = SnapshotStatus::kInvalidOptions;
                outcome.Message = "invalid golden master mode";
                return outcome;
            }

            auto record = SnapshotUpdateMode::kNever;
            if (options.Mode == GoldenMasterMode::kRecordAll)
            {
                record = SnapshotUpdateMode::kAlways;
            }
            else if (options.Mode == GoldenMasterMode::kRecordMissing)
            {
                record = SnapshotUpdateMode::kCreateMissing;
            }
            const ApprovalResult approval
                = VerifyCore(name,
                             payload,
                             ToApprovalOptions(options),
                             record,
                             options.WriteReceivedOnMismatch);
            outcome.Status = approval.Comparison.Status;
            outcome.File = approval.ApprovedFile;
            outcome.ReceivedFile = approval.ReceivedFile;
            outcome.Message = approval.Message;
            const std::string file
                = "'" + Detail::PathText(approval.ApprovedFile) + "'";
            if (outcome.Status == SnapshotStatus::kCreated)
            {
                outcome.Message = "recorded golden master " + file;
            }
            else if (outcome.Status == SnapshotStatus::kUpdated)
            {
                outcome.Message = "updated golden master " + file;
            }
            return outcome;
        }

    } // namespace

    bool
    ApprovalResult::Succeeded() const noexcept
    {
        return Status == ApprovalStatus::kApproved;
    }

    bool
    ApprovalBatchResult::Succeeded() const noexcept
    {
        return Errors.empty();
    }

    ApprovalScrubber
    ReplaceSubstringScrubber(std::string target, std::string replacement)
    {
        return [target = std::move(target),
                replacement = std::move(replacement)](std::string value) {
            if (target.empty())
            {
                return value;
            }
            std::string output;
            output.reserve(value.size());
            std::size_t cursor = 0;
            while (cursor < value.size())
            {
                const std::size_t found = value.find(target, cursor);
                if (found == std::string::npos)
                {
                    output.append(value, cursor);
                    break;
                }
                output.append(value, cursor, found - cursor);
                output.append(replacement);
                cursor = found + target.size();
            }
            return output;
        };
    }

    ApprovalScrubber
    NormalizeLineEndingsScrubber()
    {
        return [](const std::string &value) {
            return NormalizeTextLines(value);
        };
    }

    ApprovalScrubber
    StripTrailingWhitespaceScrubber()
    {
        return [](std::string value) {
            std::string output;
            output.reserve(value.size());
            std::size_t start = 0;
            while (start <= value.size())
            {
                const std::size_t newline = value.find('\n', start);
                const std::size_t lineEnd
                    = newline == std::string::npos ? value.size() : newline;
                const bool hasCr
                    = lineEnd > start && value[lineEnd - 1] == '\r';
                std::size_t trimmedEnd = hasCr ? lineEnd - 1 : lineEnd;
                while (trimmedEnd > start
                       && (value[trimmedEnd - 1] == ' '
                           || value[trimmedEnd - 1] == '\t'))
                {
                    --trimmedEnd;
                }
                output.append(value, start, trimmedEnd - start);
                if (hasCr)
                {
                    output.push_back('\r');
                }
                if (newline == std::string::npos)
                {
                    break;
                }
                output.push_back('\n');
                start = newline + 1;
            }
            return output;
        };
    }

    ApprovalResult
    VerifyApproval(std::string_view name,
                   std::string_view actual,
                   const ApprovalOptions &options)
    {
        if (options.Format == ApprovalFormat::kBinary)
        {
            ApprovalResult invalid;
            invalid.Status = ApprovalStatus::kInvalidOptions;
            invalid.Message
                = "use VerifyBinaryApproval for ApprovalFormat::kBinary";
            return invalid;
        }
        return VerifyCore(name,
                          actual,
                          options,
                          SnapshotUpdateMode::kNever,
                          true);
    }

    ApprovalResult
    VerifyBinaryApproval(std::string_view name,
                         const std::vector<std::uint8_t> &actualBytes,
                         const ApprovalOptions &options)
    {
        ApprovalOptions binaryOptions = options;
        binaryOptions.Format = ApprovalFormat::kBinary;
        const std::string raw = BytesToString(actualBytes);
        return VerifyCore(name,
                          raw,
                          binaryOptions,
                          SnapshotUpdateMode::kNever,
                          true);
    }

    ApprovalBatchResult
    ApproveReceivedFiles(const std::filesystem::path &directory, bool dryRun)
    {
        auto runnerResult = Runner::ApproveReceivedFiles(directory, dryRun);
        ApprovalBatchResult result;
        result.DryRun = runnerResult.dryRun;
        result.Promoted.reserve(runnerResult.promoted.size());
        for (auto &entry : runnerResult.promoted)
        {
            result.Promoted.push_back(
                { std::move(entry.received), std::move(entry.approved) });
        }
        result.Errors.reserve(runnerResult.errors.size());
        for (auto &err : runnerResult.errors)
        {
            result.Errors.push_back(std::move(err.message));
        }
        return result;
    }

    GoldenMasterMode
    GoldenMasterModeFromEnvironment(const char *variableName)
    {
        if (variableName == nullptr || variableName[0] == '\0')
        {
            return GoldenMasterMode::kVerify;
        }
        std::string value
            = ::Progmasoft::Catch3::Runner::ReadEnvironment(variableName);
        std::transform(value.begin(), value.end(), value.begin(), [](char ch) {
            return static_cast<char>(
                std::tolower(static_cast<unsigned char>(ch)));
        });
        if (value == "all" || value == "1" || value == "true" || value == "yes")
        {
            return GoldenMasterMode::kRecordAll;
        }
        if (value == "missing" || value == "create")
        {
            return GoldenMasterMode::kRecordMissing;
        }
        return GoldenMasterMode::kVerify;
    }

    bool
    GoldenMasterCaseResult::Succeeded() const noexcept
    {
        return Status == SnapshotStatus::kMatched
               || Status == SnapshotStatus::kCreated
               || Status == SnapshotStatus::kUpdated;
    }

    bool
    GoldenMasterResult::Succeeded() const noexcept
    {
        return Mismatched == 0 && Errors == 0;
    }

    std::string
    GoldenMasterResult::Describe() const
    {
        std::ostringstream out;
        out << "golden master: " << Total << " case(s), " << Matched
            << " matched, " << Recorded << " recorded, " << Mismatched
            << " mismatched, " << Errors << " error(s)";
        for (const auto &item : Cases)
        {
            if (!item.Succeeded())
            {
                out << "\n  - " << item.Name << ": " << item.Message;
            }
        }
        return out.str();
    }

    namespace Detail
    {

        void
        DiscardGoldenMasterReceived(std::string_view name,
                                    const GoldenMasterOptions &options)
        {
            std::filesystem::path approvedFile;
            std::filesystem::path receivedFile;
            SnapshotStatus status = SnapshotStatus::kInvalidOptions;
            std::string message;
            if (ResolveApprovalPaths(name,
                                     options.Directory,
                                     options.Format,
                                     options.Extension,
                                     approvedFile,
                                     receivedFile,
                                     status,
                                     message))
            {
                // A failure is reported by the evaluation of the case.
                static_cast<void>(DiscardReceived(receivedFile, message));
            }
        }

        std::string
        FoldGoldenMasterName(std::string name)
        {
            for (char &ch : name)
            {
                if (ch >= 'A' && ch <= 'Z')
                {
                    ch = static_cast<char>(ch - 'A' + 'a');
                }
            }
            return name;
        }

        GoldenMasterCaseResult
        EvaluateGoldenMasterCase(std::string_view name,
                                 std::string_view actual,
                                 const GoldenMasterOptions &options)
        {
            if (options.Format == ApprovalFormat::kBinary)
            {
                GoldenMasterCaseResult invalid;
                invalid.Name = std::string(name);
                invalid.Status = SnapshotStatus::kInvalidOptions;
                invalid.Message = "binary golden master producer must return "
                                  "std::vector<std::uint8_t>";
                return invalid;
            }
            return EvaluateGoldenMasterCore(name, actual, options);
        }

        GoldenMasterCaseResult
        EvaluateBinaryGoldenMasterCase(
            std::string_view name,
            const std::vector<std::uint8_t> &actualBytes,
            const GoldenMasterOptions &options)
        {
            GoldenMasterOptions binaryOptions = options;
            binaryOptions.Format = ApprovalFormat::kBinary;
            const std::string raw = BytesToString(actualBytes);
            return EvaluateGoldenMasterCore(name, raw, binaryOptions);
        }

        void
        RecordGoldenMasterOutcome(GoldenMasterResult &result,
                                  GoldenMasterCaseResult outcome)
        {
            ++result.Total;
            switch (outcome.Status)
            {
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
            result.Cases.push_back(std::move(outcome));
        }

    } // namespace Detail

} // namespace Canonique::Catch3
