// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

// An isolated temporary directory for one test, removed automatically when it
// goes out of scope. Relative paths are validated so operations cannot escape
// the sandbox via `..`, absolute paths, or symbolic links:
//
//     IsolatedFilesystem fs;
//     fs.WriteFile("config/app.ini", "mode=test\n");
//     CHECK(fs.ReadFile("config/app.ini") == "mode=test\n");
//
// `IsolatedFilesystem::WorkingDirectoryScope` temporarily points the process
// working directory at the isolated root (or a subdirectory inside it) and
// restores the previous working directory on exit.

namespace Progmasoft::Catch3
{
    class IsolatedFilesystem final
    {
    public:
        /// Creates a fresh isolated directory under the system or runner
        /// temporary directory (`std::filesystem::temp_directory_path()`).
        explicit IsolatedFilesystem(std::string_view prefix = "catch3-fs-")
            : IsolatedFilesystem(DefaultParentDirectory(), prefix)
        {}

        /// Creates a fresh isolated directory directly under `parent`.
        [[nodiscard]] static IsolatedFilesystem
        Under(const std::filesystem::path &parent,
              std::string_view prefix = "catch3-fs-")
        {
            return IsolatedFilesystem(parent, prefix);
        }

        IsolatedFilesystem(const IsolatedFilesystem &) = delete;
        IsolatedFilesystem &
        operator=(const IsolatedFilesystem &) = delete;

        IsolatedFilesystem(IsolatedFilesystem &&other) noexcept
            : root_(std::move(other.root_))
            , kept_(other.kept_)
        {
            other.root_.clear();
            other.kept_ = false;
        }

        IsolatedFilesystem &
        operator=(IsolatedFilesystem &&other) noexcept
        {
            if (this != &other)
            {
                Cleanup();
                root_ = std::move(other.root_);
                kept_ = other.kept_;
                other.root_.clear();
                other.kept_ = false;
            }
            return *this;
        }

        ~IsolatedFilesystem()
        {
            Cleanup();
        }

        /// The canonical root directory of this isolated filesystem.
        [[nodiscard]] const std::filesystem::path &
        Root() const noexcept
        {
            return root_;
        }

        /// Resolves `relative` beneath `Root()`, rejecting absolute paths,
        /// `..` escapes, and symbolic links that leave `Root()`.
        [[nodiscard]] std::filesystem::path
        Path(const std::filesystem::path &relative) const
        {
            return Resolve(relative);
        }

        /// Keeps the directory on disk after destruction when `keep` is true,
        /// for post-mortem inspection.
        void
        Keep(bool keep = true) noexcept
        {
            kept_ = keep;
        }

        /// Whether the directory will be kept when this object is destroyed.
        [[nodiscard]] bool
        Kept() const noexcept
        {
            return kept_;
        }

        /// Creates `relative` and any missing parent directories inside the
        /// isolated root, returning the resolved path.
        std::filesystem::path
        CreateDirectory(const std::filesystem::path &relative) const
        {
            const auto target = Resolve(relative);
            std::error_code error;
            std::filesystem::create_directories(target, error);
            if (error)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::CreateDirectory: could not create '"
                    + target.string() + "': " + error.message());
            }
            return target;
        }

        /// Writes `contents` verbatim (binary mode) to `relative`, creating
        /// parent directories as needed, and returns the resolved path.
        std::filesystem::path
        WriteFile(const std::filesystem::path &relative,
                  std::string_view contents) const
        {
            const auto target = ResolveFileTarget(relative, "WriteFile");
            std::ofstream output(target, std::ios::binary | std::ios::trunc);
            if (!output)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::WriteFile: could not open '"
                    + target.string() + "'");
            }
            if (!contents.empty())
            {
                output.write(contents.data(),
                             static_cast<std::streamsize>(contents.size()));
            }
            output.flush();
            if (!output)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::WriteFile: could not write '"
                    + target.string() + "'");
            }
            return target;
        }

        /// Writes `bytes` verbatim to `relative`, creating parent directories
        /// as needed, and returns the resolved path.
        std::filesystem::path
        WriteBytes(const std::filesystem::path &relative,
                   const std::vector<std::uint8_t> &bytes) const
        {
            std::string raw;
            raw.reserve(bytes.size());
            for (const std::uint8_t byte : bytes)
            {
                raw.push_back(static_cast<char>(byte));
            }
            return WriteFile(relative, raw);
        }

        /// Appends `contents` verbatim (binary mode) to `relative`, creating
        /// the file and its parent directories if absent.
        std::filesystem::path
        AppendFile(const std::filesystem::path &relative,
                   std::string_view contents) const
        {
            const auto target = ResolveFileTarget(relative, "AppendFile");
            std::ofstream output(target, std::ios::binary | std::ios::app);
            if (!output)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::AppendFile: could not open '"
                    + target.string() + "'");
            }
            if (!contents.empty())
            {
                output.write(contents.data(),
                             static_cast<std::streamsize>(contents.size()));
            }
            output.flush();
            if (!output)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::AppendFile: could not write '"
                    + target.string() + "'");
            }
            return target;
        }

        /// Reads `relative` verbatim (binary mode) into a string.
        [[nodiscard]] std::string
        ReadFile(const std::filesystem::path &relative) const
        {
            const auto target = Resolve(relative);
            std::ifstream input(target, std::ios::binary);
            if (!input)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::ReadFile: could not open '"
                    + target.string() + "'");
            }
            std::string contents{ std::istreambuf_iterator<char>(input),
                                  std::istreambuf_iterator<char>() };
            if (input.bad())
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::ReadFile: could not read '"
                    + target.string() + "'");
            }
            return contents;
        }

        /// Reads `relative` verbatim into a byte vector.
        [[nodiscard]] std::vector<std::uint8_t>
        ReadBytes(const std::filesystem::path &relative) const
        {
            const auto raw = ReadFile(relative);
            std::vector<std::uint8_t> bytes;
            bytes.reserve(raw.size());
            for (const char ch : raw)
            {
                bytes.push_back(
                    static_cast<std::uint8_t>(static_cast<unsigned char>(ch)));
            }
            return bytes;
        }

        /// Whether `relative` exists inside the isolated root.
        [[nodiscard]] bool
        Exists(const std::filesystem::path &relative) const
        {
            const auto target = Resolve(relative);
            std::error_code error;
            return std::filesystem::exists(target, error) && !error;
        }

        /// Whether `relative` is a regular file inside the isolated root.
        [[nodiscard]] bool
        IsFile(const std::filesystem::path &relative) const
        {
            const auto target = Resolve(relative);
            std::error_code error;
            return std::filesystem::is_regular_file(target, error) && !error;
        }

        /// Whether `relative` is a directory inside the isolated root.
        [[nodiscard]] bool
        IsDirectory(const std::filesystem::path &relative) const
        {
            const auto target = Resolve(relative);
            std::error_code error;
            return std::filesystem::is_directory(target, error) && !error;
        }

        /// Size in bytes of the regular file `relative`.
        [[nodiscard]] std::uintmax_t
        FileSize(const std::filesystem::path &relative) const
        {
            const auto target = Resolve(relative);
            std::error_code error;
            const auto size = std::filesystem::file_size(target, error);
            if (error)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::FileSize: could not size '"
                    + target.string() + "': " + error.message());
            }
            return size;
        }

        /// Removes a file or directory tree inside the isolated root. Returns
        /// true if anything was removed; refuses removing the root itself.
        bool
        Remove(const std::filesystem::path &relative) const
        {
            const auto target = Resolve(relative);
            if (target == root_)
            {
                throw std::invalid_argument(
                    "IsolatedFilesystem::Remove: cannot remove the root "
                    "directory");
            }
            std::error_code error;
            const auto removed = std::filesystem::remove_all(target, error);
            if (error)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::Remove: could not remove '"
                    + target.string() + "': " + error.message());
            }
            return removed > 0;
        }

        /// Copies an external file or directory tree `source` into
        /// `relativeDestination` inside the isolated root.
        std::filesystem::path
        CopyIn(const std::filesystem::path &source,
               const std::filesystem::path &relativeDestination) const
        {
            const auto target = Resolve(relativeDestination);
            std::error_code error;
            if (!std::filesystem::exists(source, error) || error)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::CopyIn: source does not exist '"
                    + source.string() + "'");
            }
            if (target != root_ && target.has_parent_path())
            {
                std::filesystem::create_directories(target.parent_path(),
                                                    error);
                if (error)
                {
                    throw std::runtime_error(
                        "IsolatedFilesystem::CopyIn: could not create parent "
                        "of '"
                        + target.string() + "': " + error.message());
                }
            }
            std::filesystem::copy(
                source,
                target,
                std::filesystem::copy_options::recursive
                    | std::filesystem::copy_options::overwrite_existing,
                error);
            if (error)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::CopyIn: could not copy '"
                    + source.string() + "' to '" + target.string()
                    + "': " + error.message());
            }
            return target;
        }

        /// Direct entries in `relative` (or `Root()` when omitted), as sorted
        /// paths relative to `Root()`.
        [[nodiscard]] std::vector<std::filesystem::path>
        List(const std::filesystem::path &relative = {}) const
        {
            const auto target = Resolve(relative);
            std::error_code error;
            std::vector<std::filesystem::path> entries;
            for (const auto &entry :
                 std::filesystem::directory_iterator(target, error))
            {
                entries.push_back(entry.path().lexically_relative(root_));
            }
            if (error)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::List: could not list '"
                    + target.string() + "': " + error.message());
            }
            std::sort(entries.begin(), entries.end());
            return entries;
        }

        /// All entries below `relative` (or `Root()` when omitted), as sorted
        /// paths relative to `Root()`.
        [[nodiscard]] std::vector<std::filesystem::path>
        ListRecursive(const std::filesystem::path &relative = {}) const
        {
            const auto target = Resolve(relative);
            std::error_code error;
            std::vector<std::filesystem::path> entries;
            for (const auto &entry :
                 std::filesystem::recursive_directory_iterator(target, error))
            {
                entries.push_back(entry.path().lexically_relative(root_));
            }
            if (error)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem::ListRecursive: could not list '"
                    + target.string() + "': " + error.message());
            }
            std::sort(entries.begin(), entries.end());
            return entries;
        }

        /// Temporarily sets the process working directory to an isolated
        /// filesystem (or a subdirectory inside it) and restores the previous
        /// working directory on destruction.
        class WorkingDirectoryScope final
        {
        public:
            explicit WorkingDirectoryScope(const IsolatedFilesystem &filesystem)
                : WorkingDirectoryScope(filesystem, std::filesystem::path{})
            {}

            WorkingDirectoryScope(const IsolatedFilesystem &filesystem,
                                  const std::filesystem::path &relativeSubdir)
                : previous_(CurrentWorkingDirectory())
                , current_(filesystem.Path(relativeSubdir))
            {
                std::error_code error;
                std::filesystem::current_path(current_, error);
                if (error)
                {
                    throw std::runtime_error(
                        "IsolatedFilesystem::WorkingDirectoryScope: could not "
                        "enter '"
                        + current_.string() + "': " + error.message());
                }
                active_ = true;
            }

            WorkingDirectoryScope(const WorkingDirectoryScope &) = delete;
            WorkingDirectoryScope &
            operator=(const WorkingDirectoryScope &) = delete;

            ~WorkingDirectoryScope()
            {
                if (active_)
                {
                    std::error_code ignored;
                    std::filesystem::current_path(previous_, ignored);
                }
            }

            [[nodiscard]] const std::filesystem::path &
            Previous() const noexcept
            {
                return previous_;
            }

            [[nodiscard]] const std::filesystem::path &
            Current() const noexcept
            {
                return current_;
            }

        private:
            static std::filesystem::path
            CurrentWorkingDirectory()
            {
                std::error_code error;
                const auto directory = std::filesystem::current_path(error);
                if (error)
                {
                    throw std::runtime_error(
                        "IsolatedFilesystem::WorkingDirectoryScope: could not "
                        "read current working directory: "
                        + error.message());
                }
                return directory;
            }

            std::filesystem::path previous_;
            std::filesystem::path current_;
            bool active_ = false;
        };

    private:
        IsolatedFilesystem(const std::filesystem::path &parent,
                           std::string_view prefix)
            : root_(CreateUniqueRoot(parent, prefix))
        {}

        static std::filesystem::path
        DefaultParentDirectory()
        {
            std::error_code error;
            const auto directory = std::filesystem::temp_directory_path(error);
            if (error || directory.empty())
            {
                throw std::runtime_error(
                    "IsolatedFilesystem: could not determine temporary "
                    "directory: "
                    + error.message());
            }
            return directory;
        }

        static void
        ValidatePrefix(std::string_view prefix)
        {
            if (prefix.empty() || prefix == "." || prefix == "..")
            {
                throw std::invalid_argument(
                    "IsolatedFilesystem: prefix must be a non-empty portable "
                    "filename prefix");
            }
            for (const unsigned char ch : prefix)
            {
                const bool letter
                    = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
                const bool digit = (ch >= '0' && ch <= '9');
                if (!letter && !digit && ch != '_' && ch != '-' && ch != '.')
                {
                    throw std::invalid_argument(
                        "IsolatedFilesystem: prefix contains unsupported "
                        "character");
                }
            }
        }

        static std::filesystem::path
        CreateUniqueRoot(const std::filesystem::path &parent,
                         std::string_view prefix)
        {
            ValidatePrefix(prefix);
            if (parent.empty())
            {
                throw std::invalid_argument(
                    "IsolatedFilesystem: parent directory must not be empty");
            }
            std::error_code error;
            std::filesystem::create_directories(parent, error);
            if (error)
            {
                throw std::runtime_error(
                    "IsolatedFilesystem: could not create parent directory '"
                    + parent.string() + "': " + error.message());
            }

            static std::atomic<std::uint64_t> counter{ 0 };
            const auto threadHash
                = std::hash<std::thread::id>{}(std::this_thread::get_id());
            for (int attempt = 0; attempt < 1024; ++attempt)
            {
                const auto stamp
                    = std::chrono::steady_clock::now().time_since_epoch().count();
                const auto sequence
                    = counter.fetch_add(1, std::memory_order_relaxed);
                const std::string name = std::string(prefix)
                                         + std::to_string(stamp) + "-"
                                         + std::to_string(threadHash) + "-"
                                         + std::to_string(sequence);
                const auto candidate = parent / name;
                error.clear();
                if (std::filesystem::create_directory(candidate, error))
                {
                    std::error_code canonError;
                    const auto canonical
                        = std::filesystem::weakly_canonical(candidate,
                                                            canonError);
                    return canonError ? candidate : canonical;
                }
                if (error)
                {
                    throw std::runtime_error(
                        "IsolatedFilesystem: could not create isolated "
                        "directory '"
                        + candidate.string() + "': " + error.message());
                }
            }
            throw std::runtime_error(
                "IsolatedFilesystem: could not allocate a unique directory "
                "under '"
                + parent.string() + "'");
        }

        [[nodiscard]] static bool
        EscapesRoot(const std::filesystem::path &relative)
        {
            if (relative.empty())
            {
                return false;
            }
            const auto first = *relative.begin();
            return first == "..";
        }

        [[nodiscard]] std::filesystem::path
        Resolve(const std::filesystem::path &relative) const
        {
            if (root_.empty())
            {
                throw std::logic_error(
                    "IsolatedFilesystem: moved-from filesystem has no root");
            }
            if (relative.is_absolute() || relative.has_root_name()
                || relative.has_root_directory())
            {
                throw std::invalid_argument(
                    "IsolatedFilesystem: path must be relative: '"
                    + relative.string() + "'");
            }
            const auto normalized = relative.lexically_normal();
            if (EscapesRoot(normalized))
            {
                throw std::invalid_argument(
                    "IsolatedFilesystem: path escapes isolated root: '"
                    + relative.string() + "'");
            }
            const auto candidate
                = (normalized.empty() || normalized == ".")
                      ? root_
                      : (root_ / normalized).lexically_normal();
            VerifyInsideRoot(candidate, relative);
            return candidate;
        }

        void
        VerifyInsideRoot(const std::filesystem::path &candidate,
                         const std::filesystem::path &original) const
        {
            std::error_code error;
            const auto canonical
                = std::filesystem::weakly_canonical(candidate, error);
            if (error)
            {
                return;
            }
            if (canonical == root_)
            {
                return;
            }
            const auto rel = canonical.lexically_relative(root_);
            if (rel.empty() || EscapesRoot(rel) || rel.is_absolute())
            {
                throw std::invalid_argument(
                    "IsolatedFilesystem: path escapes isolated root via "
                    "symlink: '"
                    + original.string() + "'");
            }
        }

        [[nodiscard]] std::filesystem::path
        ResolveFileTarget(const std::filesystem::path &relative,
                          const char *operation) const
        {
            const auto target = Resolve(relative);
            if (target == root_)
            {
                throw std::invalid_argument(
                    std::string("IsolatedFilesystem::") + operation
                    + ": file path must not be the root directory");
            }
            if (target.has_parent_path())
            {
                std::error_code error;
                std::filesystem::create_directories(target.parent_path(),
                                                    error);
                if (error)
                {
                    throw std::runtime_error(
                        std::string("IsolatedFilesystem::") + operation
                        + ": could not create parent directory of '"
                        + target.string() + "': " + error.message());
                }
            }
            return target;
        }

        void
        MakeWritableBeforeRemoval() const noexcept
        {
            std::error_code error;
            std::filesystem::permissions(
                root_,
                std::filesystem::perms::owner_all,
                std::filesystem::perm_options::add,
                error);
            error.clear();
            const auto end = std::filesystem::recursive_directory_iterator();
            for (auto it = std::filesystem::recursive_directory_iterator(
                     root_,
                     std::filesystem::directory_options::skip_permission_denied,
                     error);
                 !error && it != end;
                 it.increment(error))
            {
                std::error_code statusError;
                const auto status = it->symlink_status(statusError);
                if (statusError || std::filesystem::is_symlink(status))
                {
                    continue;
                }
                std::error_code permError;
                std::filesystem::permissions(
                    it->path(),
                    std::filesystem::is_directory(status)
                        ? std::filesystem::perms::owner_all
                        : std::filesystem::perms::owner_write,
                    std::filesystem::perm_options::add,
                    permError);
            }
        }

        void
        Cleanup() noexcept
        {
            if (root_.empty() || kept_)
            {
                return;
            }
            MakeWritableBeforeRemoval();
            std::error_code ignored;
            std::filesystem::remove_all(root_, ignored);
            root_.clear();
        }

        std::filesystem::path root_;
        bool kept_ = false;
    };
} // namespace Progmasoft::Catch3
