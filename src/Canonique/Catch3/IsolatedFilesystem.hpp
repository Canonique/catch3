// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Canonique/Catch3/Detail/PathText.hpp>
#include <Progmasoft/Catch3/Internal/Enforce.hpp>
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

#if defined(__MINGW32__)
#    include <Progmasoft/Catch3/Internal/WindowsHProxy.hpp>
#endif

// An isolated temporary directory for one test, removed automatically when it
// goes out of scope:
//
//     IsolatedFilesystem fs;
//     fs.WriteFile("config/app.ini", "mode=test\n");
//     CHECK(fs.ReadFile("config/app.ini") == "mode=test\n");
//
// It protects a test against its own mistakes, not against hostile code. Its
// operations take relative paths and refuse one that leads outside the root,
// through `..` or through a symbolic link or junction, and one through a link
// whose target does not exist. CopyIn refuses a source tree with a link to a
// directory outside it. Removal, by Remove() or the destructor, deletes a link
// and never what it leads to, and nothing at all when the root or a directory
// above it was replaced.
//
// It does not protect against another process or thread that changes the tree
// while an operation runs, against hard links to files outside, or against
// code that uses the paths Path() returns after putting a link there.
//
// `IsolatedFilesystem::WorkingDirectoryScope` temporarily points the working
// directory of the whole process at the root or a directory inside it.

namespace Canonique::Catch3
{
    namespace Detail
    {
        /// Whether `path`, with the status `status`, leads somewhere else: a
        /// symbolic link or a Windows junction.
        [[nodiscard]] inline bool
        IsFilesystemLink(const std::filesystem::path &path,
                         const std::filesystem::file_status &status) noexcept
        {
#if defined(__MINGW32__)
            // libstdc++ shows a junction as an ordinary directory.
            const DWORD attributes = GetFileAttributesW(path.c_str());
            return std::filesystem::is_symlink(status)
                   || (attributes != INVALID_FILE_ATTRIBUTES
                       && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0);
#elif defined(_MSC_VER)
            static_cast<void>(path);
            return std::filesystem::is_symlink(status)
                   || status.type() == std::filesystem::file_type::junction;
#else
            static_cast<void>(path);
            return std::filesystem::is_symlink(status);
#endif
        }

        /// Whether the canonical path `path` is `directory` or below it.
        [[nodiscard]] inline bool
        IsInside(const std::filesystem::path &directory,
                 const std::filesystem::path &path)
        {
            const auto relative = path.lexically_relative(directory);
            return !relative.empty() && *relative.begin() != "..";
        }
    } // namespace Detail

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
                Fail("CreateDirectory", "could not create", target, error);
            }
            return target;
        }

        /// Writes `contents` verbatim (binary mode) to `relative`, creating
        /// parent directories as needed, and returns the resolved path.
        std::filesystem::path
        WriteFile(const std::filesystem::path &relative,
                  std::string_view contents) const
        {
            return Write(relative, contents, std::ios::trunc, "WriteFile");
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
            return Write(relative, contents, std::ios::app, "AppendFile");
        }

        /// Reads `relative` verbatim (binary mode) into a string.
        [[nodiscard]] std::string
        ReadFile(const std::filesystem::path &relative) const
        {
            const auto target = Resolve(relative);
            std::error_code error;
            std::ifstream input;
            if (!std::filesystem::is_directory(target, error))
            {
                input.open(target, std::ios::binary);
            }
            if (!input.is_open())
            {
                Fail("ReadFile", "could not open", target);
            }
            std::string contents{ std::istreambuf_iterator<char>(input),
                                  std::istreambuf_iterator<char>() };
            if (input.bad())
            {
                Fail("ReadFile", "could not read", target);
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
                Fail("FileSize", "could not size", target, error);
            }
            return size;
        }

        /// Removes a file or directory tree inside the isolated root; a link
        /// is removed itself, wherever it leads. Returns true if anything was
        /// removed; refuses removing the root itself.
        bool
        Remove(const std::filesystem::path &relative) const
        {
            const auto target = Resolve(relative, false);
            if (target == root_)
            {
                Invalid("Remove: cannot remove the root directory");
            }
            std::error_code error;
            const bool removed = RemoveTree(target, error);
            if (error)
            {
                Fail("Remove", "could not remove", target, error);
            }
            return removed;
        }

        /// Copies an external file or directory tree `source` into
        /// `relativeDestination` inside the isolated root, replacing files
        /// that are there. A file copied onto a directory goes into it.
        /// `source` may be a link. Inside a source tree, a link to a file is
        /// copied as that file, wherever it is: Bazel's runfiles are such
        /// links. A link to a directory is followed when it stays inside the
        /// tree and refused otherwise. Nothing is written when a link or a
        /// destination is refused.
        std::filesystem::path
        CopyIn(const std::filesystem::path &source,
               const std::filesystem::path &relativeDestination) const
        {
            auto target = Resolve(relativeDestination);
            std::error_code error;
            const auto status = std::filesystem::status(source, error);
            if (error || !std::filesystem::exists(status))
            {
                Fail("CopyIn", "source does not exist", source, error);
            }

            std::vector<CopyStep> steps;
            if (std::filesystem::is_directory(status))
            {
                const auto tree = std::filesystem::canonical(source, error);
                if (error)
                {
                    Fail("CopyIn", "could not resolve", source, error);
                }
                const auto where
                    = std::filesystem::weakly_canonical(target, error);
                if (!error && Detail::IsInside(tree, where))
                {
                    Invalid("CopyIn: cannot copy a directory into itself: '"
                            + Detail::PathText(source) + "'");
                }
                std::vector<std::filesystem::path> above{ tree };
                PlanCopy(tree, tree, relativeDestination, above, steps);
            }
            else if (std::filesystem::is_regular_file(status))
            {
                auto destination = relativeDestination;
                if (std::filesystem::is_directory(target, error))
                {
                    destination /= source.filename();
                    target = Resolve(destination);
                }
                steps.push_back(
                    { source, ResolveCopyTarget(destination, false) });
            }
            else
            {
                Invalid("CopyIn: source is neither a file nor a directory: '"
                        + Detail::PathText(source) + "'");
            }

            if (target != root_)
            {
                std::filesystem::create_directories(target.parent_path(),
                                                    error);
                if (error)
                {
                    Fail("CopyIn",
                         "could not create the parent of",
                         target,
                         error);
                }
            }
            for (const auto &step : steps)
            {
                if (step.Source.empty())
                {
                    std::filesystem::create_directories(step.Target, error);
                }
                else if (std::filesystem::exists(step.Target, error)
                         && std::filesystem::equivalent(step.Source,
                                                        step.Target,
                                                        error))
                {
                    Invalid("CopyIn: source and destination are one file: '"
                            + Detail::PathText(step.Source) + "'");
                }
                else
                {
                    std::filesystem::copy_file(
                        step.Source,
                        step.Target,
                        std::filesystem::copy_options::overwrite_existing,
                        error);
                }
                if (error)
                {
                    Fail("CopyIn", "could not copy to", step.Target, error);
                }
            }
            return target;
        }

        /// Direct entries in `relative` (or `Root()` when omitted), as sorted
        /// paths relative to `Root()`.
        [[nodiscard]] std::vector<std::filesystem::path>
        List(const std::filesystem::path &relative = {}) const
        {
            return Entries<std::filesystem::directory_iterator>(relative,
                                                                "List");
        }

        /// All entries below `relative` (or `Root()` when omitted), as sorted
        /// paths relative to `Root()`. Links are listed, not followed.
        [[nodiscard]] std::vector<std::filesystem::path>
        ListRecursive(const std::filesystem::path &relative = {}) const
        {
            return Entries<std::filesystem::recursive_directory_iterator>(
                relative,
                "ListRecursive");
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
                    Fail("WorkingDirectoryScope",
                         "could not enter",
                         current_,
                         error);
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
                    Error("WorkingDirectoryScope: could not read the current "
                          "working directory: "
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

        struct CopyStep final
        {
            /// Empty for a directory to create.
            std::filesystem::path Source;
            std::filesystem::path Target;
        };

        [[noreturn]] static void
        Invalid(const std::string &message)
        {
            ::Catch::throw_exception(
                std::invalid_argument("IsolatedFilesystem::" + message));
        }

        [[noreturn]] static void
        Error(const std::string &message)
        {
            ::Catch::throw_exception(
                std::runtime_error("IsolatedFilesystem::" + message));
        }

        [[noreturn]] static void
        Fail(const char *operation,
             const char *what,
             const std::filesystem::path &path,
             const std::error_code &error = {})
        {
            std::string message = std::string(operation) + ": " + what + " '"
                                  + Detail::PathText(path) + "'";
            if (error)
            {
                message += ": " + error.message();
            }
            Error(message);
        }

        static std::filesystem::path
        DefaultParentDirectory()
        {
            std::error_code error;
            const auto directory = std::filesystem::temp_directory_path(error);
            if (error || directory.empty())
            {
                Error("could not determine the temporary directory: "
                      + error.message());
            }
            return directory;
        }

        static void
        ValidatePrefix(std::string_view prefix)
        {
            if (prefix.empty() || prefix == "." || prefix == "..")
            {
                Invalid("prefix must be a non-empty portable filename prefix");
            }
            for (const unsigned char ch : prefix)
            {
                const bool letter
                    = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
                const bool digit = (ch >= '0' && ch <= '9');
                if (!letter && !digit && ch != '_' && ch != '-' && ch != '.')
                {
                    Invalid("prefix contains an unsupported character");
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
                Invalid("parent directory must not be empty");
            }
            std::error_code error;
            std::filesystem::create_directories(parent, error);
            if (error)
            {
                Fail("Under",
                     "could not create the parent directory",
                     parent,
                     error);
            }

            static std::atomic<std::uint64_t> counter{ 0 };
            const auto threadHash
                = std::hash<std::thread::id>{}(std::this_thread::get_id());
            for (int attempt = 0; attempt < 1024; ++attempt)
            {
                const auto stamp = std::chrono::steady_clock::now()
                                       .time_since_epoch()
                                       .count();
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
                    const auto canonical
                        = std::filesystem::canonical(candidate, error);
                    if (error)
                    {
                        Fail("Under", "could not resolve", candidate, error);
                    }
                    return canonical;
                }
                if (error)
                {
                    Fail("Under", "could not create", candidate, error);
                }
            }
            Fail("Under",
                 "could not allocate a unique directory under",
                 parent);
        }

        /// The root as long as it is still the directory that was made: not
        /// removed, not a link, and reached through no new link.
        [[nodiscard]] bool
        RootIsInPlace() const
        {
            std::error_code error;
            const auto status = std::filesystem::symlink_status(root_, error);
            if (error || !std::filesystem::is_directory(status)
                || Detail::IsFilesystemLink(root_, status))
            {
                return false;
            }
            const auto canonical = std::filesystem::canonical(root_, error);
            return !error && canonical == root_;
        }

        /// The path of `relative` below the root. Every link on the way, the
        /// last one too unless `followLast` is false, has to lead to
        /// something inside the root.
        [[nodiscard]] std::filesystem::path
        Resolve(const std::filesystem::path &relative,
                bool followLast = true) const
        {
            if (root_.empty())
            {
                ::Catch::throw_exception(std::logic_error(
                    "IsolatedFilesystem: moved-from filesystem has no root"));
            }
            if (relative.is_absolute() || relative.has_root_name()
                || relative.has_root_directory())
            {
                Invalid("Path: path must be relative: '"
                        + Detail::PathText(relative) + "'");
            }
            auto normalized = relative.lexically_normal();
            // "link/" would name what the link leads to.
            if (!normalized.empty() && !normalized.has_filename())
            {
                normalized = normalized.parent_path();
            }
            if (!normalized.empty() && *normalized.begin() == "..")
            {
                Invalid("Path: path escapes the isolated root: '"
                        + Detail::PathText(relative) + "'");
            }
            if (!RootIsInPlace())
            {
                Fail("Path", "the root was removed or replaced", root_);
            }
            if (normalized.empty() || normalized == ".")
            {
                return root_;
            }

            auto current = root_;
            for (auto part = normalized.begin(); part != normalized.end();
                 ++part)
            {
                current /= *part;
                std::error_code error;
                const auto status
                    = std::filesystem::symlink_status(current, error);
                if (error)
                {
                    // Nothing further down exists, or the operation itself
                    // will report why it cannot be reached.
                    break;
                }
                if (!Detail::IsFilesystemLink(current, status)
                    || (!followLast && std::next(part) == normalized.end()))
                {
                    continue;
                }
                const auto target = std::filesystem::canonical(current, error);
                if (error)
                {
                    Invalid("Path: a link whose target does not exist: '"
                            + Detail::PathText(relative) + "'");
                }
                if (!Detail::IsInside(root_, target))
                {
                    Invalid("Path: path escapes the isolated root via a "
                            "link: '"
                            + Detail::PathText(relative) + "'");
                }
            }
            return root_ / normalized;
        }

        [[nodiscard]] std::filesystem::path
        ResolveFileTarget(const std::filesystem::path &relative,
                          const char *operation) const
        {
            const auto target = Resolve(relative);
            if (target == root_ || !relative.has_filename())
            {
                Invalid(std::string(operation) + ": not a file path: '"
                        + Detail::PathText(relative) + "'");
            }
            std::error_code error;
            std::filesystem::create_directories(target.parent_path(), error);
            if (error)
            {
                Fail(operation,
                     "could not create the parent of",
                     target,
                     error);
            }
            return target;
        }

        std::filesystem::path
        Write(const std::filesystem::path &relative,
              std::string_view contents,
              std::ios::openmode mode,
              const char *operation) const
        {
            const auto target = ResolveFileTarget(relative, operation);
            std::ofstream output(target, std::ios::binary | mode);
            if (!output)
            {
                Fail(operation, "could not open", target);
            }
            output.write(contents.data(),
                         static_cast<std::streamsize>(contents.size()));
            output.close();
            if (output.fail())
            {
                Fail(operation, "could not write", target);
            }
            return target;
        }

        template<typename Iterator>
        [[nodiscard]] std::vector<std::filesystem::path>
        Entries(const std::filesystem::path &relative,
                const char *operation) const
        {
            const auto target = Resolve(relative);
            std::error_code error;
            std::vector<std::filesystem::path> entries;
            for (Iterator entry(target, error), end; !error && entry != end;
                 entry.increment(error))
            {
                entries.push_back(entry->path().lexically_relative(root_));
            }
            if (error)
            {
                Fail(operation, "could not list", target, error);
            }
            std::sort(entries.begin(), entries.end());
            return entries;
        }

        /// The destination of one copied file or directory, refused when what
        /// is there cannot take it.
        [[nodiscard]] std::filesystem::path
        ResolveCopyTarget(const std::filesystem::path &relative,
                          bool directory) const
        {
            auto target = Resolve(relative);
            std::error_code error;
            const auto status = std::filesystem::status(target, error);
            if (std::filesystem::exists(status)
                && std::filesystem::is_directory(status) != directory)
            {
                Invalid("CopyIn: a file and a directory cannot replace each "
                        "other: '"
                        + Detail::PathText(target) + "'");
            }
            return target;
        }

        /// Plans the copy of the directory `directory` of the source tree
        /// `tree` to `destination`. `above` holds the canonical directories
        /// on the way down, to refuse a link that would loop.
        void
        PlanCopy(const std::filesystem::path &tree,
                 const std::filesystem::path &directory,
                 const std::filesystem::path &destination,
                 std::vector<std::filesystem::path> &above,
                 std::vector<CopyStep> &steps) const
        {
            steps.push_back({ {}, ResolveCopyTarget(destination, true) });
            std::error_code error;
            std::filesystem::directory_iterator entry(directory, error);
            for (const std::filesystem::directory_iterator end;
                 !error && entry != end;
                 entry.increment(error))
            {
                auto source = entry->path();
                const auto name = source.filename();
                auto status = entry->symlink_status(error);
                if (error)
                {
                    break;
                }
                if (Detail::IsFilesystemLink(source, status))
                {
                    const auto target
                        = std::filesystem::canonical(source, error);
                    if (error)
                    {
                        Invalid("CopyIn: a link that leads nowhere: '"
                                + Detail::PathText(source) + "'");
                    }
                    status = std::filesystem::status(target, error);
                    if (error)
                    {
                        break;
                    }
                    if (std::filesystem::is_directory(status)
                        && !Detail::IsInside(tree, target))
                    {
                        Invalid("CopyIn: a link to a directory outside the "
                                "source tree: '"
                                + Detail::PathText(source) + "'");
                    }
                    source = target;
                }
                if (std::filesystem::is_directory(status))
                {
                    if (std::find(above.begin(), above.end(), source)
                        != above.end())
                    {
                        Invalid("CopyIn: links form a cycle at '"
                                + Detail::PathText(entry->path()) + "'");
                    }
                    above.push_back(source);
                    PlanCopy(tree, source, destination / name, above, steps);
                    above.pop_back();
                }
                else if (std::filesystem::is_regular_file(status))
                {
                    steps.push_back(
                        { source,
                          ResolveCopyTarget(destination / name, false) });
                }
                else
                {
                    Invalid("CopyIn: neither a file nor a directory: '"
                            + Detail::PathText(entry->path()) + "'");
                }
            }
            if (error)
            {
                Fail("CopyIn", "could not read", directory, error);
            }
        }

        /// Removes `target` and what is below it without following a link,
        /// making read-only directories writable first. Returns whether there
        /// was something to remove; `error` holds the first failure.
        static bool
        RemoveTree(const std::filesystem::path &target,
                   std::error_code &error) noexcept
        {
            std::error_code step;
            const auto status = std::filesystem::symlink_status(target, step);
            if (status.type() == std::filesystem::file_type::not_found)
            {
                return false;
            }
            const bool directory = std::filesystem::is_directory(status)
                                   && !Detail::IsFilesystemLink(target, status);
            if (directory)
            {
                std::filesystem::permissions(target,
                                             std::filesystem::perms::owner_all,
                                             std::filesystem::perm_options::add,
                                             step);
                std::vector<std::filesystem::path> children;
                std::filesystem::directory_iterator entry(target, step);
                for (const std::filesystem::directory_iterator end;
                     !step && entry != end;
                     entry.increment(step))
                {
                    children.push_back(entry->path());
                }
                if (step && !error)
                {
                    error = step;
                }
                for (const auto &child : children)
                {
                    RemoveTree(child, error);
                }
            }
#if defined(_WIN32)
            // A read-only file cannot be deleted on Windows.
            else if (std::filesystem::is_regular_file(status))
            {
                std::filesystem::permissions(
                    target,
                    std::filesystem::perms::owner_write,
                    std::filesystem::perm_options::add,
                    step);
            }
#endif
            step.clear();
            std::filesystem::remove(target, step);
            if (step && !error)
            {
                error = step;
            }
            return true;
        }

        void
        Cleanup() noexcept
        {
            if (root_.empty() || kept_)
            {
                return;
            }
            std::error_code ignored;
            if (RootIsInPlace())
            {
                RemoveTree(root_, ignored);
            }
            else
            {
                // A link left where the root was is removed, not followed.
                // Behind a replaced parent nothing is ours to remove.
                const auto status
                    = std::filesystem::symlink_status(root_, ignored);
                const auto parent
                    = std::filesystem::canonical(root_.parent_path(), ignored);
                if (!ignored && parent == root_.parent_path()
                    && Detail::IsFilesystemLink(root_, status))
                {
                    std::filesystem::remove(root_, ignored);
                }
            }
            root_.clear();
        }

        std::filesystem::path root_;
        bool kept_ = false;
    };
} // namespace Canonique::Catch3
