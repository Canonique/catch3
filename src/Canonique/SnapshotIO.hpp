// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

// The files of text, JSON, XML, binary and approval snapshots: their names,
// reading, atomic writing and the create, compare and update lifecycle.

#include <Canonique/Catch3/Detail/PathText.hpp>
#include <Progmasoft/Catch3/Snapshot.hpp>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <system_error>

namespace Canonique::Catch3::Detail
{
    [[nodiscard]] bool
    IsSafeSnapshotName(std::string_view name) noexcept;

    [[nodiscard]] bool
    IsSafeSnapshotExtension(std::string_view extension) noexcept;

    [[nodiscard]] bool
    IsValidUpdateMode(::Progmasoft::Catch3::SnapshotUpdateMode mode) noexcept;

    /// Writes `contents` to a temporary file beside `destination` and moves it
    /// there in one step, so a reader never sees half a file. Without
    /// `replaceExisting` a file that already exists is left alone and the
    /// write fails. The temporary name matches no snapshot or received file.
    [[nodiscard]] bool
    WriteSnapshotFile(const std::filesystem::path &destination,
                      std::string_view contents,
                      bool replaceExisting,
                      std::error_code &error);

    /// Validates an existing snapshot path, which must be a regular file and
    /// not a symbolic link, and reads its bytes when it is there. On failure
    /// it sets `result.Status` and `result.Message` and returns false.
    [[nodiscard]] bool
    InspectAndReadSnapshotFile(const std::filesystem::path &file,
                               bool &exists,
                               std::string &contents,
                               ::Progmasoft::Catch3::SnapshotResult &result);

    /// Compares the stored bytes of a snapshot with the output under test.
    using SnapshotComparer = std::function<::Progmasoft::Catch3::SnapshotResult(
        const std::string &stored)>;

    /// The bytes to store for the output under test.
    using SnapshotSerializer = std::function<std::string()>;

    /// The lifecycle every snapshot format shares, for the file `result.File`:
    /// a missing file is created unless `mode` is kNever, an existing one is
    /// compared, and kAlways rewrites one that does not match, including one
    /// that cannot be parsed.
    [[nodiscard]] ::Progmasoft::Catch3::SnapshotResult
    RunSnapshot(::Progmasoft::Catch3::SnapshotUpdateMode mode,
                ::Progmasoft::Catch3::SnapshotResult result,
                const SnapshotComparer &compare,
                const SnapshotSerializer &serialize);
} // namespace Canonique::Catch3::Detail
