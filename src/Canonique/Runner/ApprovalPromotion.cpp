// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Runner/Files.hpp>
#include <algorithm>
#include <system_error>
#include <utility>

#include "ApprovalPromotion.hpp"

namespace Canonique::Catch3::Runner
{
    namespace
    {
        using Detail::PathText;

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
                errorMessage = "failed to inspect '" + PathText(path)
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
                errorMessage
                    = "refusing to use symbolic link '" + PathText(path) + "'";
                return true;
            }
            if (status.type() != std::filesystem::file_type::regular)
            {
                errorMessage
                    = "path '" + PathText(path) + "' is not a regular file";
                return true;
            }
            exists = true;
            return false;
        }

        /// Collects the received files below `root`. Unlike a
        /// recursive_directory_iterator, which ends the whole scan at its
        /// first error, this records the error and goes on elsewhere.
        void
        FindReceived(const std::filesystem::path &root,
                     std::vector<ApprovalPromotionEntry> &candidates,
                     std::vector<ApprovalPromotionError> &errors)
        {
            std::vector<std::filesystem::path> pending{ root };
            while (!pending.empty())
            {
                const auto directory = std::move(pending.back());
                pending.pop_back();
                std::error_code error;
                std::filesystem::directory_iterator entry(directory, error);
                for (const std::filesystem::directory_iterator end;
                     !error && entry != end;
                     entry.increment(error))
                {
                    std::error_code statusError;
                    const auto status = entry->symlink_status(statusError);
                    if (statusError)
                    {
                        errors.push_back(
                            { entry->path(),
                              "failed to inspect '" + PathText(entry->path())
                                  + "': " + statusError.message() });
                    }
                    else if (std::filesystem::is_directory(status))
                    {
                        pending.push_back(entry->path());
                    }
                    else if (auto approved
                             = ApprovedPathForReceived(entry->path()))
                    {
                        candidates.push_back(
                            { entry->path(), std::move(*approved) });
                    }
                }
                if (error)
                {
                    errors.push_back({ directory,
                                       "failed to scan approval directory '"
                                           + PathText(directory)
                                           + "': " + error.message() });
                }
            }
        }
    } // namespace

    std::optional<std::filesystem::path>
    ApprovedPathForReceived(const std::filesystem::path &receivedPath)
    {
        // In the native encoding: converting a Windows name to the code page
        // can fail.
        const auto filename = receivedPath.filename().native();
        const auto received = std::filesystem::path(".received.").native();
        const auto marker = filename.rfind(received);
        if (marker == std::filesystem::path::string_type::npos || marker == 0
            || marker + received.size() >= filename.size())
        {
            return std::nullopt;
        }
        auto approved = filename.substr(0, marker);
        approved += std::filesystem::path(".approved.").native();
        approved += filename.substr(marker + received.size());
        return receivedPath.parent_path() / std::filesystem::path(approved);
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
            result.errors.push_back({ rootDirectory,
                                      "approval directory '"
                                          + PathText(rootDirectory)
                                          + "' does not exist" });
            return result;
        }
        if (rootStatus.type() == std::filesystem::file_type::symlink)
        {
            result.errors.push_back(
                { rootDirectory,
                  "refusing to traverse symbolic link directory '"
                      + PathText(rootDirectory) + "'" });
            return result;
        }
        if (rootStatus.type() != std::filesystem::file_type::directory)
        {
            result.errors.push_back({ rootDirectory,
                                      "approval path '"
                                          + PathText(rootDirectory)
                                          + "' is not a directory" });
            return result;
        }

        std::vector<ApprovalPromotionEntry> candidates;
        FindReceived(rootDirectory, candidates, result.errors);

        std::sort(candidates.begin(),
                  candidates.end(),
                  [](const ApprovalPromotionEntry &left,
                     const ApprovalPromotionEntry &right) {
                      return left.received < right.received;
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

            const auto moveError = ::Progmasoft::Catch3::Runner::MoveIntoPlace(
                candidate.received,
                candidate.approved,
                true);
            if (moveError)
            {
                result.errors.push_back({ candidate.approved,
                                          "cannot replace '"
                                              + PathText(candidate.approved)
                                              + "': " + moveError.message() });
                continue;
            }
            result.promoted.push_back(std::move(candidate));
        }

        return result;
    }
} // namespace Canonique::Catch3::Runner
