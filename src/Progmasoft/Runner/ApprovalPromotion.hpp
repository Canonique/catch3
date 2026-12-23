// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Progmasoft::Catch3::Runner
{
    /// One pending approval file promoted from received to approved.
    struct ApprovalPromotionEntry final
    {
        std::filesystem::path received;
        std::filesystem::path approved;
    };

    /// One error encountered while inspecting or promoting approval files.
    struct ApprovalPromotionError final
    {
        std::filesystem::path file;
        std::string message;
    };

    /// Result of scanning a directory tree for pending received approval files.
    struct ApprovalPromotionResult final
    {
        std::vector<ApprovalPromotionEntry> promoted;
        std::vector<ApprovalPromotionError> errors;
        bool dryRun = false;

        [[nodiscard]] bool
        Succeeded() const noexcept
        {
            return errors.empty();
        }
    };

    /// Maps a received approval path (`name.received.ext`) to its matching
    /// approved path (`name.approved.ext`). Returns `std::nullopt` when the
    /// filename does not match that pattern.
    [[nodiscard]] std::optional<std::filesystem::path>
    ApprovedPathForReceived(const std::filesystem::path &receivedPath);

    /// Recursively finds received approval files beneath `rootDirectory` and
    /// promotes each regular file to its matching approved file atomically
    /// (or reports what would be promoted when `dryRun` is true). Symbolic
    /// links and non-regular files are refused.
    [[nodiscard]] ApprovalPromotionResult
    ApproveReceivedFiles(const std::filesystem::path &rootDirectory,
                         bool dryRun = false);
} // namespace Progmasoft::Catch3::Runner
