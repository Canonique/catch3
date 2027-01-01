// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// Names and files of baselines, and reading them. Whatever is in a file is
// checked before it is used: its kinds, its sizes and that its numbers are
// finite. A file that fails is an error, never an empty comparison that passes.

#include <Canonique/Catch3/Detail/PathText.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <system_error>
#include <utility>

#include "../../Progmasoft/Runner/Files.hpp"
#include "BenchmarkBaseline.hpp"
#include "BenchmarkReport.hpp"

namespace Canonique::Catch3::Runner
{
    namespace
    {
        using Canonique::Catch3::Detail::PathText;
        using Progmasoft::Catch3::Runner::Error;
        using Progmasoft::Catch3::Runner::Expected;
        using Progmasoft::Catch3::Runner::JsonValue;
        using Progmasoft::Catch3::Runner::Status;

        constexpr std::size_t kLongestName = 64;

        bool
        IsNameCharacter(char character) noexcept
        {
            return (character >= 'a' && character <= 'z')
                   || (character >= 'A' && character <= 'Z')
                   || (character >= '0' && character <= '9') || character == '-'
                   || character == '_' || character == '.';
        }

        /// A device of Windows, which any extension leaves one.
        bool
        IsReservedName(std::string_view name) noexcept
        {
            const std::string_view stem = name.substr(0, name.find('.'));
            std::string upper(stem);
            for (char &character : upper)
            {
                if (character >= 'a' && character <= 'z')
                {
                    character = static_cast<char>(character - 'a' + 'A');
                }
            }
            if (upper == "CON" || upper == "PRN" || upper == "AUX"
                || upper == "NUL")
            {
                return true;
            }
            const std::string_view device
                = std::string_view{ upper }.substr(0, 3);
            return upper.size() == 4U && (device == "COM" || device == "LPT")
                   && upper[3] >= '0' && upper[3] <= '9';
        }

        /// A member of an untrusted object that has to be a string.
        bool
        IsText(const JsonValue &value) noexcept
        {
            return value.IsString()
                   && value.AsString().size() <= kBenchBaselineText;
        }

        bool
        IsCount(const JsonValue &value) noexcept
        {
            if (!value.IsNumber())
            {
                return false;
            }
            const double number = value.AsNumber();
            return number >= 0.0 && number <= 9.0e15
                   && !(std::floor(number) < number);
        }

        bool
        IsList(const JsonValue &value, std::size_t most) noexcept
        {
            return value.IsArray() && value.Items().size() <= most;
        }

        Error
        Damaged(const std::string &what)
        {
            return Error{ "is damaged: " + what };
        }

        /// The samples of a result, split by the processes that measured.
        Status
        ReadSamples(const JsonValue &result,
                    const std::string &label,
                    std::vector<std::vector<double>> &processes,
                    std::size_t &all)
        {
            const JsonValue &samples = result["sampleNanoseconds"];
            if (samples.IsNull())
            {
                return Error{ "has no samples for " + label
                              + ", which a comparison needs; make it again "
                                "with --bench-baseline=save:NAME or "
                                "--bench-format=json" };
            }
            if (!IsList(samples, kBenchBaselineSamples))
            {
                return Damaged("the samples of " + label
                               + " are not a list of at most "
                               + std::to_string(kBenchBaselineSamples));
            }
            all += samples.Items().size();
            if (all > kBenchBaselineAllSamples)
            {
                return Damaged("it has more than "
                               + std::to_string(kBenchBaselineAllSamples)
                               + " samples");
            }
            std::vector<std::size_t> sizes;
            const JsonValue &split = result["processSamples"];
            if (split.IsNull())
            {
                sizes.push_back(samples.Items().size());
            }
            else
            {
                if (!IsList(split, kBenchBaselineItems))
                {
                    return Damaged("the processes of " + label);
                }
                std::size_t sum = 0;
                for (const JsonValue &size : split.Items())
                {
                    if (!IsCount(size)
                        || size.AsUnsigned() > samples.Items().size())
                    {
                        return Damaged("the processes of " + label);
                    }
                    sizes.push_back(
                        static_cast<std::size_t>(size.AsUnsigned()));
                    sum += sizes.back();
                }
                if (sum != samples.Items().size())
                {
                    return Damaged("the processes of " + label
                                   + " do not add up to its samples");
                }
            }
            std::size_t next = 0;
            for (const std::size_t size : sizes)
            {
                std::vector<double> own;
                own.reserve(size);
                for (std::size_t index = 0; index < size; ++index)
                {
                    const JsonValue &sample = samples.Items()[next++];
                    if (!sample.IsNumber() || !std::isfinite(sample.AsNumber()))
                    {
                        return Damaged("a sample of " + label
                                       + " is not a finite number");
                    }
                    own.push_back(sample.AsNumber());
                }
                processes.push_back(std::move(own));
            }
            return Status::Ok();
        }

        Status
        ReadCell(const JsonValue &cell,
                 BenchIdentities &identities,
                 BenchMeasurements &into,
                 std::size_t &all)
        {
            const JsonValue &type = cell["type"];
            const JsonValue &threads = cell["threads"];
            if (!cell.IsObject() || (!type.IsNull() && !IsText(type))
                || (!threads.IsNull() && !IsCount(threads))
                || !IsList(cell["arguments"], kBenchBaselineArguments)
                || !IsList(cell["results"], kBenchBaselineItems))
            {
                return Damaged("a cell");
            }
            for (const JsonValue &argument : cell["arguments"].Items())
            {
                if (!argument.IsNumber())
                {
                    return Damaged("an argument of a cell");
                }
            }
            for (const JsonValue &result : cell["results"].Items())
            {
                const JsonValue &time = result["nanosecondsPerIteration"];
                if (!result.IsObject() || !IsText(result["name"])
                    || (!time.IsNull()
                        && !(time.IsNumber()
                             && std::isfinite(time.AsNumber()))))
                {
                    return Damaged("a result");
                }
                BenchIdentities::Identity identity
                    = identities.Result(cell, result);
                BenchMeasured measured;
                measured.label = std::move(identity.label);
                if (!time.IsNull())
                {
                    measured.nanoseconds = time.AsNumber();
                }
                if (auto status = ReadSamples(result,
                                              measured.label,
                                              measured.processes,
                                              all);
                    !status)
                {
                    return status;
                }
                if (into.results.size() >= kBenchBaselineItems)
                {
                    return Damaged("it has more than "
                                   + std::to_string(kBenchBaselineItems)
                                   + " results");
                }
                into.results.emplace(std::move(identity.key),
                                     std::move(measured));
            }
            return Status::Ok();
        }
    } // namespace

    Expected<BenchBaselineRequest>
    ParseBenchBaseline(std::string_view text)
    {
        constexpr std::string_view save = "save:";
        constexpr std::string_view compare = "compare:";
        BenchBaselineRequest request;
        if (text.substr(0, save.size()) == save)
        {
            request.action = BenchBaselineAction::kSave;
            request.value = text.substr(save.size());
        }
        else if (text.substr(0, compare.size()) == compare)
        {
            request.action = BenchBaselineAction::kCompare;
            request.value = text.substr(compare.size());
        }
        else
        {
            if (text.empty())
            {
                return Error{ "--bench-baseline takes save:NAME, compare:NAME "
                              "or a file" };
            }
            request.action = BenchBaselineAction::kFile;
            request.value = text;
            return request;
        }
        if (!ValidBenchBaselineName(request.value))
        {
            return Error{ "'" + Visible(request.value)
                          + "' cannot name a baseline: use up to 64 letters, "
                            "digits, '-', '_' and '.', with no '.' at either "
                            "end, no '..' and no device name of Windows" };
        }
        return request;
    }

    bool
    ValidBenchBaselineName(std::string_view name) noexcept
    {
        return !name.empty() && name.size() <= kLongestName
               && name.front() != '.' && name.back() != '.'
               && name.find("..") == std::string_view::npos
               && std::all_of(name.begin(), name.end(), IsNameCharacter)
               && !IsReservedName(name);
    }

    std::filesystem::path
    BenchBaselineFile(const std::filesystem::path &directory,
                      std::string_view binary,
                      std::string_view name)
    {
        std::string file;
        for (const char character : binary)
        {
            file.push_back(IsNameCharacter(character) ? character : '_');
        }
        file += '.';
        file += name;
        file += ".baseline.json";
        return directory / file;
    }

    void
    BenchIdentities::Entry(const JsonValue &entry)
    {
        const std::string &test = entry["test"].AsString();
        const std::string &name = entry["name"].AsString();
        // The lengths keep one name from running into the next.
        std::string key = std::to_string(test.size()) + ':' + test
                          + std::to_string(name.size()) + ':' + name;
        const std::size_t occurrence = entries_[key]++;
        entry_ = std::move(key) + '#' + std::to_string(occurrence);
        name_ = name == test ? name : test + " / " + name;
        benchmark_ = name;
        results_.clear();
    }

    BenchIdentities::Identity
    BenchIdentities::Result(const JsonValue &cell, const JsonValue &result)
    {
        const std::string &type = cell["type"].AsString();
        const std::string &name = result["name"].AsString();
        std::string arguments;
        for (const JsonValue &argument : cell["arguments"].Items())
        {
            if (!arguments.empty())
            {
                arguments += ", ";
            }
            arguments += argument.NumberText().empty()
                             ? std::to_string(argument.AsInteger())
                             : argument.NumberText();
        }
        const std::string threads
            = cell["threads"].IsNumber()
                  ? std::to_string(cell["threads"].AsUnsigned())
                  : std::string{};

        Identity identity;
        identity.key = entry_ + std::to_string(type.size()) + ':' + type + '('
                       + arguments + ')' + threads + ':'
                       + std::to_string(name.size()) + ':' + name;
        const std::size_t occurrence = results_[identity.key]++;
        identity.key += '#' + std::to_string(occurrence);

        std::string label = name_;
        if (name != benchmark_)
        {
            label += " / " + name;
        }
        if (!type.empty())
        {
            label += " [" + type + "]";
        }
        if (!arguments.empty())
        {
            label += " (" + arguments + ")";
        }
        if (!threads.empty())
        {
            label += " threads " + threads;
        }
        identity.label = Visible(ValidUtf8(label));
        return identity;
    }

    Expected<BenchMeasurements>
    ReadBenchMeasurements(const JsonValue &document)
    {
        if (!document.IsObject()
            || document["format"].AsString() != "catch3-bench")
        {
            return Error{ "is not a catch3-bench report" };
        }
        const JsonValue &version = document["version"];
        if (!IsCount(version) || version.AsUnsigned() == 0U)
        {
            return Damaged("it has no format version");
        }
        if (version.AsUnsigned() > static_cast<unsigned>(kBenchReportVersion))
        {
            return Error{ "was written by a newer Catch3: its format version "
                          "is "
                          + std::to_string(version.AsUnsigned())
                          + ", and this one reads "
                          + std::to_string(kBenchReportVersion) };
        }
        const JsonValue &benchmarks = document["benchmarks"];
        if (!IsList(benchmarks, kBenchBaselineItems))
        {
            return Damaged("it has no list of benchmarks");
        }

        BenchMeasurements measurements;
        const JsonValue &platform = document["platform"];
        if (platform.IsObject())
        {
            measurements.platform = platform;
        }
        for (const auto &[key, target] :
             { std::pair<std::string_view, std::string *>{
                   "catch3",
                   &measurements.catch3 },
               std::pair<std::string_view, std::string *>{
                   "commit",
                   &measurements.commit } })
        {
            if (IsText(document[key]))
            {
                *target = Visible(ValidUtf8(document[key].AsString()));
            }
        }

        BenchIdentities identities;
        std::size_t all = 0;
        for (const JsonValue &entry : benchmarks.Items())
        {
            if (!entry.IsObject() || !IsText(entry["test"])
                || !IsText(entry["name"])
                || !IsList(entry["cells"], kBenchBaselineItems))
            {
                return Damaged("a benchmark");
            }
            identities.Entry(entry);
            for (const JsonValue &cell : entry["cells"].Items())
            {
                if (auto status = ReadCell(cell, identities, measurements, all);
                    !status)
                {
                    return status.GetError();
                }
            }
        }
        if (measurements.results.empty())
        {
            return Error{ "has no results to compare with" };
        }
        return measurements;
    }

    Expected<BenchMeasurements>
    LoadBenchBaseline(const std::filesystem::path &file)
    {
        const std::string where = "the baseline '" + PathText(file) + "' ";
        std::error_code error;
        // Anything else, such as a device, has no end to read to.
        if (!std::filesystem::is_regular_file(file, error))
        {
            return Error{ where + "is not a file that can be read" };
        }
        const auto size = std::filesystem::file_size(file, error);
        if (error || size > kBenchBaselineBytes)
        {
            return Error{ where
                          + "is larger than 64 MiB, or its size cannot "
                            "be read" };
        }
        const auto text = Progmasoft::Catch3::Runner::ReadFile(file);
        if (!text)
        {
            return text.GetError();
        }
        const auto document = Progmasoft::Catch3::Runner::ParseJson(
            *text,
            Progmasoft::Catch3::Runner::JsonNumbers::kKeepText);
        if (!document)
        {
            return Error{ where
                          + "is damaged: " + document.GetError().Message() };
        }
        auto measurements = ReadBenchMeasurements(*document);
        if (!measurements)
        {
            return Error{ where + measurements.GetError().Message() };
        }
        return measurements;
    }

    Status
    SaveBenchBaseline(const std::filesystem::path &file,
                      const JsonValue &document)
    {
        const std::string text = document.ToString();
        // What cannot be read back is not worth keeping.
        if (text.size() > kBenchBaselineBytes)
        {
            return Error{ "the results are larger than the 64 MiB a baseline "
                          "may be" };
        }
        if (auto read = ReadBenchMeasurements(document); !read)
        {
            return Error{ "the results " + read.GetError().Message() };
        }
        return Progmasoft::Catch3::Runner::WriteFileAtomically(file, text);
    }
} // namespace Canonique::Catch3::Runner
