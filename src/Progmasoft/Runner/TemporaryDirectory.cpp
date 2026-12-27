// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Catch3/Runner.hpp>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <system_error>

#include "Process.hpp"
#include "TemporaryDirectory.hpp"

#if !defined(_WIN32)
#    include <cerrno>
#    include <dirent.h>
#    include <fcntl.h>
#    include <sys/stat.h>
#endif

namespace Progmasoft::Catch3::Runner
{
    namespace
    {
        constexpr std::array<const char *, 3> kVariables
            = { "TMPDIR", "TMP", "TEMP" };

        std::mutex &
        CurrentMutex()
        {
            static auto *mutex = new std::mutex();
            return *mutex;
        }

        std::string &
        Current()
        {
            static auto *directory = new std::string();
            return *directory;
        }

        void
        SetVariable(const char *name, const std::optional<std::string> &value)
        {
#if defined(_WIN32)
            // An empty value removes the variable.
            _putenv_s(name, value ? value->c_str() : "");
#else
            if (value)
            {
                setenv(name, value->c_str(), 1);
            }
            else
            {
                unsetenv(name);
            }
#endif
        }
    } // namespace

    TemporaryDirectoryScope::TemporaryDirectoryScope(
        const std::string &directory)
    {
        if (directory.empty())
        {
            return;
        }
#if !defined(_WIN32)
        bool created = (::mkdir(directory.c_str(), 0700) == 0);
        if (!created && errno == ENOENT)
        {
            const auto slash = directory.rfind('/');
            if (slash != std::string::npos && slash > 0)
            {
                const std::string parent = directory.substr(0, slash);
                if (::mkdir(parent.c_str(), 0700) == 0 || errno == EEXIST)
                {
                    created = (::mkdir(directory.c_str(), 0700) == 0);
                }
            }
        }
        if (!created && errno != EEXIST)
        {
            std::error_code error;
            std::filesystem::create_directories(directory, error);
            if (error)
            {
                return;
            }
        }
#else
        std::error_code error;
        std::filesystem::create_directories(directory, error);
        if (error)
        {
            return;
        }
#endif
        active_ = true;
        for (std::size_t index = 0; index < kVariables.size(); ++index)
        {
            if (HasEnvironment(kVariables[index]))
            {
                previous_[index] = ReadEnvironment(kVariables[index]);
            }
            SetVariable(kVariables[index], directory);
        }
        const std::scoped_lock lock{ CurrentMutex() };
        Current() = directory;
        Restamp(directory);
    }

    TemporaryDirectoryScope::~TemporaryDirectoryScope()
    {
        if (!active_)
        {
            return;
        }
        for (std::size_t index = 0; index < kVariables.size(); ++index)
        {
            SetVariable(kVariables[index], previous_[index]);
        }
        const std::scoped_lock lock{ CurrentMutex() };
        Current().clear();
    }

    void
    TemporaryDirectoryScope::EnsureEnvironment(
        const std::string &directory) const
    {
        if (!active_ || directory.empty())
        {
            return;
        }
        for (const char *name : kVariables)
        {
#if defined(_WIN32)
            if (ReadEnvironment(name) != directory)
            {
                SetVariable(name, directory);
            }
#else
            // NOLINTNEXTLINE(concurrency-mt-unsafe): worker test setup runs on
            // the test thread
            const char *current = std::getenv(name);
            if (current == nullptr || directory != current)
            {
                SetVariable(name, directory);
            }
#endif
        }
    }

    bool
    TemporaryDirectoryScope::EnsureActive(const std::string &directory)
    {
        if (!active_ || directory.empty())
        {
            return false;
        }
        std::error_code error;
        const auto status = std::filesystem::symlink_status(directory, error);
        if (status.type() == std::filesystem::file_type::not_found)
        {
            error.clear();
            std::filesystem::create_directories(directory, error);
            if (error || !IsRealDirectory(directory))
            {
                stamped_ = false;
                return false;
            }
            Restamp(directory);
        }
        else if (error || !std::filesystem::is_directory(status)
                 || std::filesystem::is_symlink(status))
        {
            stamped_ = false;
            return false;
        }
        EnsureEnvironment(directory);
        return true;
    }

    bool
    TemporaryDirectoryScope::IsUntouchedEmpty(
        const std::string &directory) const
    {
#if !defined(_WIN32)
        if (!active_ || !stamped_ || directory.empty())
        {
            return false;
        }
        struct stat st{};
        if (lstat(directory.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
        {
            return false;
        }
        if (static_cast<std::uint64_t>(st.st_dev) != dev_
            || static_cast<std::uint64_t>(st.st_ino) != ino_)
        {
            return false;
        }
#    if defined(__APPLE__)
        return st.st_mtimespec.tv_sec == 1 && st.st_mtimespec.tv_nsec == 0;
#    else
        return st.st_mtim.tv_sec == 1 && st.st_mtim.tv_nsec == 0;
#    endif
#else
        static_cast<void>(directory);
        return false;
#endif
    }

    void
    TemporaryDirectoryScope::Restamp(const std::string &directory)
    {
        stamped_ = false;
#if !defined(_WIN32)
        if (!active_ || directory.empty() || !IsRealDirectory(directory)
            || !IsDirectoryEmpty(directory))
        {
            return;
        }
        struct timespec times[2]{};
        times[0].tv_sec = 1;
        times[0].tv_nsec = 0;
        times[1].tv_sec = 1;
        times[1].tv_nsec = 0;
        if (utimensat(AT_FDCWD, directory.c_str(), times, AT_SYMLINK_NOFOLLOW)
            != 0)
        {
            return;
        }
        struct stat st{};
        if (lstat(directory.c_str(), &st) != 0 || !S_ISDIR(st.st_mode))
        {
            return;
        }
#    if defined(__APPLE__)
        const bool matched
            = st.st_mtimespec.tv_sec == 1 && st.st_mtimespec.tv_nsec == 0;
#    else
        const bool matched = st.st_mtim.tv_sec == 1 && st.st_mtim.tv_nsec == 0;
#    endif
        if (matched)
        {
            dev_ = static_cast<std::uint64_t>(st.st_dev);
            ino_ = static_cast<std::uint64_t>(st.st_ino);
            stamped_ = true;
        }
#else
        static_cast<void>(directory);
#endif
    }

    bool
    IsRealDirectory(const std::string &directory)
    {
        if (directory.empty())
        {
            return false;
        }
        std::error_code error;
        const auto status = std::filesystem::symlink_status(directory, error);
        return !error && std::filesystem::is_directory(status)
               && !std::filesystem::is_symlink(status);
    }

    bool
    IsDirectoryEmpty(const std::string &directory)
    {
        if (directory.empty())
        {
            return true;
        }
#if !defined(_WIN32)
        DIR *dir = opendir(directory.c_str());
        if (dir == nullptr)
        {
            return true;
        }
        bool empty = true;
        while (const dirent *entry = readdir(dir))
        {
            if (std::strcmp(entry->d_name, ".") != 0
                && std::strcmp(entry->d_name, "..") != 0)
            {
                empty = false;
                break;
            }
        }
        closedir(dir);
        return empty;
#else
        std::error_code error;
        const bool empty = std::filesystem::is_empty(directory, error);
        return error ? true : empty;
#endif
    }

    bool
    ClearDirectoryContents(const std::string &directory)
    {
        if (!IsRealDirectory(directory))
        {
            return false;
        }
        std::error_code error;
        bool ok = true;
        for (const auto &entry :
             std::filesystem::directory_iterator(directory, error))
        {
            if (error)
            {
                ok = false;
                break;
            }
            std::error_code removeError;
            std::filesystem::remove_all(entry.path(), removeError);
            if (removeError)
            {
                ok = false;
            }
        }
        if (error)
        {
            ok = false;
        }
        return ok && IsDirectoryEmpty(directory);
    }
} // namespace Progmasoft::Catch3::Runner

namespace Progmasoft::Catch3
{
    std::filesystem::path
    TestTemporaryDirectory()
    {
        {
            const std::scoped_lock lock{ Runner::CurrentMutex() };
            if (!Runner::Current().empty())
            {
                return std::filesystem::path{ Runner::Current() };
            }
        }
        std::error_code error;
        auto directory = std::filesystem::temp_directory_path(error);
        return error ? std::filesystem::path{ "." } : directory;
    }
} // namespace Progmasoft::Catch3
