// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Runner/Files.hpp>
#include <fstream>
#include <iterator>
#include <utility>

#include "SnapshotIO.hpp"

namespace Canonique::Catch3::Detail
{
    using ::Progmasoft::Catch3::SnapshotResult;
    using ::Progmasoft::Catch3::SnapshotStatus;
    using ::Progmasoft::Catch3::SnapshotUpdateMode;

    namespace
    {
        [[nodiscard]] bool
        WriteNewFile(const std::filesystem::path &file,
                     std::string_view contents)
        {
            std::ofstream output(file, std::ios::binary | std::ios::trunc);
            if (!output)
            {
                return false;
            }
            output.write(contents.data(),
                         static_cast<std::streamsize>(contents.size()));
            output.close();
            return !output.fail();
        }

        [[nodiscard]] SnapshotResult
        FailedWrite(SnapshotResult result,
                    const char *what,
                    const std::error_code &error)
        {
            result.Status = SnapshotStatus::kIoError;
            result.Message = std::string("could not ") + what
                             + " snapshot file " + PathText(result.File) + ": "
                             + error.message();
            return result;
        }
    } // namespace

    bool
    IsSafeSnapshotName(std::string_view name) noexcept
    {
        if (name.empty() || name == "." || name == "..")
        {
            return false;
        }
        for (const unsigned char character : name)
        {
            const bool isLetter = (character >= 'a' && character <= 'z')
                                  || (character >= 'A' && character <= 'Z');
            const bool isDigit = character >= '0' && character <= '9';
            if (!isLetter && !isDigit && character != '_' && character != '-'
                && character != '.')
            {
                return false;
            }
        }
        return true;
    }

    bool
    IsSafeSnapshotExtension(std::string_view extension) noexcept
    {
        if (extension.size() < 2 || extension.front() != '.'
            || extension.find("..") != std::string_view::npos)
        {
            return false;
        }
        return IsSafeSnapshotName(extension.substr(1));
    }

    bool
    IsValidUpdateMode(SnapshotUpdateMode mode) noexcept
    {
        return mode == SnapshotUpdateMode::kNever
               || mode == SnapshotUpdateMode::kCreateMissing
               || mode == SnapshotUpdateMode::kAlways;
    }

    bool
    WriteSnapshotFile(const std::filesystem::path &destination,
                      std::string_view contents,
                      bool replaceExisting,
                      std::error_code &error)
    {
        error.clear();
        const auto temporary
            = destination.parent_path()
              / (".catch3-" + ::Progmasoft::Catch3::Runner::UniqueName()
                 + ".tmp");
        if (!WriteNewFile(temporary, contents))
        {
            error = std::make_error_code(std::errc::io_error);
        }
        else
        {
            error
                = ::Progmasoft::Catch3::Runner::MoveIntoPlace(temporary,
                                                              destination,
                                                              replaceExisting);
        }
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        return !error;
    }

    bool
    InspectAndReadSnapshotFile(const std::filesystem::path &file,
                               bool &exists,
                               std::string &contents,
                               SnapshotResult &result)
    {
        exists = false;
        contents.clear();
        const auto fail = [&](const std::string &what) {
            result.Status = SnapshotStatus::kIoError;
            result.Message = what + ": " + PathText(file);
            return false;
        };

        std::error_code error;
        const auto status = std::filesystem::symlink_status(file, error);
        if (status.type() == std::filesystem::file_type::not_found)
        {
            return true;
        }
        if (error)
        {
            return fail("could not inspect snapshot file (" + error.message()
                        + ")");
        }
        exists = true;
        if (std::filesystem::is_symlink(status))
        {
            return fail("snapshot files must not be symbolic links");
        }
        if (!std::filesystem::is_regular_file(status))
        {
            return fail("snapshot path is not a regular file");
        }

        std::ifstream input(file, std::ios::binary);
        if (!input)
        {
            return fail("could not open snapshot file for reading");
        }
        contents.assign(std::istreambuf_iterator<char>(input),
                        std::istreambuf_iterator<char>());
        if (input.bad())
        {
            return fail("could not read snapshot file");
        }
        return true;
    }

    SnapshotResult
    RunSnapshot(SnapshotUpdateMode mode,
                SnapshotResult result,
                const SnapshotComparer &compare,
                const SnapshotSerializer &serialize)
    {
        bool exists = false;
        std::string stored;
        if (!InspectAndReadSnapshotFile(result.File, exists, stored, result))
        {
            return result;
        }

        std::error_code error;
        if (!exists)
        {
            if (mode == SnapshotUpdateMode::kNever)
            {
                result.Status = SnapshotStatus::kMismatched;
                result.Message
                    = "snapshot file does not exist: " + PathText(result.File);
                return result;
            }
            std::filesystem::create_directories(result.File.parent_path(),
                                                error);
            if (!error
                && WriteSnapshotFile(result.File, serialize(), false, error))
            {
                result.Status = SnapshotStatus::kCreated;
                result.Message = "snapshot created";
                return result;
            }
            // Another process may have created it in the meantime.
            std::error_code ignored;
            if (!std::filesystem::is_regular_file(result.File, ignored))
            {
                return FailedWrite(std::move(result), "create", error);
            }
            if (!InspectAndReadSnapshotFile(result.File,
                                            exists,
                                            stored,
                                            result))
            {
                return result;
            }
        }

        SnapshotResult compared = compare(stored);
        compared.File = result.File;
        if (compared.Status == SnapshotStatus::kMatched)
        {
            return compared;
        }
        if (mode != SnapshotUpdateMode::kAlways)
        {
            compared.Message += " (snapshot " + PathText(compared.File) + ")";
            return compared;
        }
        if (!WriteSnapshotFile(compared.File, serialize(), true, error))
        {
            return FailedWrite(std::move(compared), "update", error);
        }
        compared.Status = SnapshotStatus::kUpdated;
        compared.Message = "snapshot updated";
        return compared;
    }
} // namespace Canonique::Catch3::Detail
