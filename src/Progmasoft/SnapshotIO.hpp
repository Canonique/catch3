// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Snapshot.hpp>

#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>

namespace Progmasoft::Catch3::Detail
{
    [[nodiscard]] bool
    IsSafeSnapshotName(std::string_view name) noexcept;

    [[nodiscard]] bool
    IsSafeSnapshotExtension(std::string_view extension) noexcept;

    [[nodiscard]] bool
    IsValidUpdateMode(SnapshotUpdateMode mode) noexcept;

    [[nodiscard]] bool
    WriteSnapshotFileAtomically(const std::filesystem::path &destination,
                                std::string_view contents,
                                bool replaceExisting,
                                std::error_code &error);

    /// Validates an existing snapshot path (rejecting symlinks and non-regular
    /// files) and reads its raw bytes when present. Returns false on I/O error
    /// and populates `result.Status` and `result.Message`.
    [[nodiscard]] bool
    InspectAndReadSnapshotFile(const std::filesystem::path &file,
                               bool &exists,
                               std::string &contents,
                               SnapshotResult &result);
} // namespace Progmasoft::Catch3::Detail
