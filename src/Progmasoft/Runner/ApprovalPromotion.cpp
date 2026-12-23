// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include "ApprovalPromotion.hpp"

#include "Files.hpp"

#include <algorithm>
#include <string_view>
#include <system_error>
#include <utility>

namespace Progmasoft::Catch3::Runner
{
    namespace
    {
        constexpr std::string_view kReceivedMarker = ".received.";
        constexpr std::string_view kApprovedMarker = ".approved.";

        bool
        IsUnsafeTarget(const std::filesystem::path &path,
                       bool &exists,
                       std::string &errorMessage)
        {
            std::error_code error;
            const auto status = std::filesystem::symlink_status(path, error);
            if (error)
            {
                if (error == std::errc::no_such_file_or_directory)
                {
                    exists = false;
                    return false;
                }
                errorMessage = "failed to inspect '" + path.string()
                               + "': " + error.message();
                return true;
            }
            if (status.type() == std::filesystem::file_type::not_found)
            {
                exists = false;
                return false;
            }
            if (status.type() == std::filesystem::file_type::symlink)
            {
                errorMessage = "refusing to use symbolic link '"
                               + path.string() + "'";
                return true;
            }
            if (status.type() != std::filesystem::file_type::regular)
            {
                errorMessage = "path '" + path.string()
                               + "' is not a regular file";
                return true;
            }
            exists = true;
            return false;
        }
    } // namespace

    std::optional<std::filesystem::path>
    ApprovedPathForReceived(const std::filesystem::path &receivedPath)
    {
        const std::string filename = receivedPath.filename().string();
        const std::size_t marker = filename.rfind(kReceivedMarker);
        if (marker == std::string::npos || marker == 0)
        {
            return std::nullopt;
        }
        const std::size_t extensionStart = marker + kReceivedMarker.size();
        if (extensionStart >= filename.size())
        {
            return std::nullopt;
        }
        std::string approvedName;
        approvedName.reserve(filename.size());
        approvedName.append(filename, 0, marker);
        approvedName.append(kApprovedMarker);
        approvedName.append(filename, extensionStart);
        return receivedPath.parent_path() / approvedName;
    }

    ApprovalPromotionResult
    ApproveReceivedFiles(const std::filesystem::path &rootDirectory,
                         bool dryRun)
    {
        ApprovalPromotionResult result;
        result.dryRun = dryRun;

        if (rootDirectory.empty())
        {
            result.errors.push_back(
                { rootDirectory, "approval directory cannot be empty" });
            return result;
        }

        std::error_code error;
        const auto rootStatus
            = std::filesystem::symlink_status(rootDirectory, error);
        if (error || rootStatus.type() == std::filesystem::file_type::not_found)
        {
            result.errors.push_back(
                { rootDirectory,
                  "approval directory '" + rootDirectory.string()
                      + "' does not exist" });
            return result;
        }
        if (rootStatus.type() == std::filesystem::file_type::symlink)
        {
            result.errors.push_back(
                { rootDirectory,
                  "refusing to traverse symbolic link directory '"
                      + rootDirectory.string() + "'" });
            return result;
        }
        if (rootStatus.type() != std::filesystem::file_type::directory)
        {
            result.errors.push_back(
                { rootDirectory,
                  "approval path '" + rootDirectory.string()
                      + "' is not a directory" });
            return result;
        }

        std::vector<ApprovalPromotionEntry> candidates;
        std::filesystem::recursive_directory_iterator iterator(
            rootDirectory, std::filesystem::directory_options::none, error);
        if (error)
        {
            result.errors.push_back(
                { rootDirectory,
                  "failed to scan approval directory '" + rootDirectory.string()
                      + "': " + error.message() });
            return result;
        }

        const std::filesystem::recursive_directory_iterator end;
        for (; iterator != end; iterator.increment(error))
        {
            if (error)
            {
                result.errors.push_back(
                    { rootDirectory,
                      "failed while scanning approval directory: "
                          + error.message() });
                break;
            }
            const auto &entryPath = iterator->path();
            auto approvedPath = ApprovedPathForReceived(entryPath);
            if (!approvedPath)
            {
                continue;
            }
            candidates.push_back({ entryPath, std::move(*approvedPath) });
        }

        std::sort(candidates.begin(),
                  candidates.end(),
                  [](const ApprovalPromotionEntry &left,
                     const ApprovalPromotionEntry &right) {
                      return left.received.generic_string()
                             < right.received.generic_string();
                  });

        for (auto &candidate : candidates)
        {
            bool receivedExists = false;
            std::string problem;
            if (IsUnsafeTarget(candidate.received, receivedExists, problem))
            {
                result.errors.push_back(
                    { candidate.received, std::move(problem) });
                continue;
            }
            if (!receivedExists)
            {
                continue;
            }

            bool approvedExists = false;
            if (IsUnsafeTarget(candidate.approved, approvedExists, problem))
            {
                result.errors.push_back(
                    { candidate.approved, std::move(problem) });
                continue;
            }

            if (dryRun)
            {
                result.promoted.push_back(std::move(candidate));
                continue;
            }

            auto contents = ReadFile(candidate.received);
            if (!contents)
            {
                result.errors.push_back(
                    { candidate.received, contents.GetError().Message() });
                continue;
            }
            auto written = WriteFileAtomically(candidate.approved, *contents);
            if (!written)
            {
                result.errors.push_back(
                    { candidate.approved, written.GetError().Message() });
                continue;
            }
            std::error_code removeError;
            std::filesystem::remove(candidate.received, removeError);
            if (removeError)
            {
                result.errors.push_back(
                    { candidate.received,
                      "promoted to '" + candidate.approved.string()
                          + "', but failed to remove received file: "
                          + removeError.message() });
                continue;
            }
            result.promoted.push_back(std::move(candidate));
        }

        return result;
    }
} // namespace Progmasoft::Catch3::Runner
