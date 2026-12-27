// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>

namespace Progmasoft::Catch3::Runner
{
    /// Gives the test that runs while it lives a temporary directory of its
    /// own: it creates the directory, points TMPDIR, TMP and TEMP at it and
    /// makes `TestTemporaryDirectory` return it. The variables get their
    /// previous values back afterwards; the directory stays, because the
    /// runner decides whether to keep it.
    class TemporaryDirectoryScope final
    {
    public:
        explicit TemporaryDirectoryScope(const std::string &directory);
        TemporaryDirectoryScope(const TemporaryDirectoryScope &) = delete;
        TemporaryDirectoryScope &
        operator=(const TemporaryDirectoryScope &) = delete;
        ~TemporaryDirectoryScope();

        /// Restores TMPDIR/TMP/TEMP if a test modified them without filesystem
        /// syscalls.
        void
        EnsureEnvironment(const std::string &directory) const;

        /// Re-applies TMPDIR/TMP/TEMP if a test modified them and recreates
        /// `directory` if it was deleted. Returns false if `directory` was
        /// replaced by a symlink or non-directory or cannot be recreated.
        [[nodiscard]] bool
        EnsureActive(const std::string &directory);

        /// Fast check: returns true when `directory` is verified via a single
        /// `lstat` to be the same non-symlink directory with its untouched
        /// empty sentinel timestamp (zero directory scans).
        [[nodiscard]] bool
        IsUntouchedEmpty(const std::string &directory) const;

        /// Re-stamps the empty sentinel timestamp after `directory` has been
        /// cleared or recreated.
        void
        Restamp(const std::string &directory);

    private:
        bool active_ = false;
        std::array<std::optional<std::string>, 3> previous_;
        std::uint64_t dev_ = 0;
        std::uint64_t ino_ = 0;
        bool stamped_ = false;
    };

    /// Returns true if `directory` exists as a real directory (not a symlink).
    [[nodiscard]] bool
    IsRealDirectory(const std::string &directory);

    /// Returns true if `directory` does not exist or contains no entries.
    [[nodiscard]] bool
    IsDirectoryEmpty(const std::string &directory);

    /// Removes every entry inside `directory`, leaving `directory` itself
    /// intact and empty. Refuses to iterate symlinks or non-directories and
    /// returns false if any entry could not be removed.
    [[nodiscard]] bool
    ClearDirectoryContents(const std::string &directory);
} // namespace Progmasoft::Catch3::Runner
