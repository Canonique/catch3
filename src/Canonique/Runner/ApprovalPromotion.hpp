// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/Detail/PathText.hpp>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace Canonique::Catch3::Runner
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

    /// Finds the received files below `rootDirectory` and renames each over
    /// its approved file, one atomic step per file (with `dryRun`, only lists
    /// them). Symbolic links and other non-regular files are refused, and
    /// linked directories are not entered. A directory that cannot be read is
    /// an error; the files found elsewhere are still promoted.
    [[nodiscard]] ApprovalPromotionResult
    ApproveReceivedFiles(const std::filesystem::path &rootDirectory,
                         bool dryRun = false);
} // namespace Canonique::Catch3::Runner
