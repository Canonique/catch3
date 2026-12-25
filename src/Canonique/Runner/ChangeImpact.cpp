// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Detail/PathText.hpp>
#include <Canonique/Runner/ChangeImpact.hpp>
#include <Progmasoft/Runner/Files.hpp>
#include <Progmasoft/Runner/Git.hpp>
#include <Progmasoft/Runner/Json.hpp>
#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>
#include <system_error>
#include <utility>

namespace Canonique::Catch3::Runner
{
    namespace
    {
        using Detail::PathText;
        using Progmasoft::Catch3::Runner::JsonValue;
        using Progmasoft::Catch3::Runner::ParseJson;
        using Progmasoft::Catch3::Runner::ReadFile;
        using Progmasoft::Catch3::Runner::SameSourceFile;

        CoverageMapLoadResult
        LoadFailure(std::string message)
        {
            CoverageMapLoadResult result;
            result.error = std::move(message);
            return result;
        }

        CoverageMapLoadResult
        LoadFailure(const std::filesystem::path &file,
                    const std::string &message)
        {
            return LoadFailure(PathText(file) + ": " + message);
        }

        /// Maximum lines expanded from a single diff hunk before falling back
        /// to whole-file impact to avoid excessive memory on pathological
        /// input.
        constexpr std::size_t kMaxHunkLines = 1000000;

        constexpr std::uint64_t kCoverageMapVersion = 1;

        void
        SortAndUnique(std::vector<std::size_t> &values)
        {
            std::sort(values.begin(), values.end());
            values.erase(std::unique(values.begin(), values.end()),
                         values.end());
        }

        bool
        StartsWith(std::string_view text, std::string_view prefix) noexcept
        {
            return text.size() >= prefix.size()
                   && text.substr(0, prefix.size()) == prefix;
        }

        /// Parses a non-negative base-10 integer starting at `position`.
        bool
        ParseSize(std::string_view text,
                  std::size_t &position,
                  std::size_t &value) noexcept
        {
            if (position >= text.size() || text[position] < '0'
                || text[position] > '9')
            {
                return false;
            }
            std::size_t result = 0;
            constexpr std::size_t kLimit
                = std::numeric_limits<std::size_t>::max() / 10;
            while (position < text.size() && text[position] >= '0'
                   && text[position] <= '9')
            {
                const auto digit
                    = static_cast<std::size_t>(text[position] - '0');
                if (result > kLimit
                    || (result == kLimit
                        && digit
                               > std::numeric_limits<std::size_t>::max() % 10))
                {
                    return false;
                }
                result = result * 10 + digit;
                ++position;
            }
            value = result;
            return true;
        }

        /// Decodes a Git diff path token (either bare or C-quoted `"..."`).
        std::string
        UnquoteGitPath(std::string_view raw)
        {
            while (!raw.empty() && (raw.front() == ' ' || raw.front() == '\t'))
            {
                raw.remove_prefix(1);
            }
            if (raw.empty())
            {
                return {};
            }
            if (raw.front() != '"')
            {
                const auto tab = raw.find('\t');
                if (tab != std::string_view::npos)
                {
                    raw = raw.substr(0, tab);
                }
                return std::string{ raw };
            }
            std::string decoded;
            decoded.reserve(raw.size());
            std::size_t index = 1;
            while (index < raw.size() && raw[index] != '"')
            {
                if (raw[index] != '\\' || index + 1 >= raw.size())
                {
                    decoded.push_back(raw[index]);
                    ++index;
                    continue;
                }
                ++index;
                const char escaped = raw[index];
                if (escaped >= '0' && escaped <= '7' && index + 2 < raw.size()
                    && raw[index + 1] >= '0' && raw[index + 1] <= '7'
                    && raw[index + 2] >= '0' && raw[index + 2] <= '7')
                {
                    const unsigned byte
                        = static_cast<unsigned>(escaped - '0') * 64U
                          + static_cast<unsigned>(raw[index + 1] - '0') * 8U
                          + static_cast<unsigned>(raw[index + 2] - '0');
                    decoded.push_back(static_cast<char>(byte));
                    index += 3;
                    continue;
                }
                switch (escaped)
                {
                    case '\\':
                    case '"':
                        decoded.push_back(escaped);
                        break;
                    case 't':
                        decoded.push_back('\t');
                        break;
                    case 'r':
                        decoded.push_back('\r');
                        break;
                    case 'n':
                        decoded.push_back('\n');
                        break;
                    default:
                        decoded.push_back(escaped);
                        break;
                }
                ++index;
            }
            return decoded;
        }

        std::string
        StripDiffPrefix(std::string path)
        {
            if (path == "/dev/null")
            {
                return {};
            }
            if (StartsWith(path, "a/") || StartsWith(path, "b/"))
            {
                path.erase(0, 2);
            }
            return path;
        }

        /// Reads one token (quoted or unquoted) from a `diff --git` header.
        std::string
        NextDiffHeaderToken(std::string_view line, std::size_t &position)
        {
            while (position < line.size() && line[position] == ' ')
            {
                ++position;
            }
            if (position >= line.size())
            {
                return {};
            }
            if (line[position] == '"')
            {
                const std::size_t start = position;
                ++position;
                while (position < line.size())
                {
                    if (line[position] == '\\' && position + 1 < line.size())
                    {
                        position += 2;
                        continue;
                    }
                    if (line[position] == '"')
                    {
                        ++position;
                        break;
                    }
                    ++position;
                }
                return UnquoteGitPath(line.substr(start, position - start));
            }
            const std::size_t start = position;
            while (position < line.size() && line[position] != ' ')
            {
                ++position;
            }
            return std::string{ line.substr(start, position - start) };
        }

        /// Extracts the destination path from `diff --git a/<p> b/<p>` as a
        /// fallback for binary patches that omit `---`/`+++` lines.
        std::string
        ParseDiffGitDestination(std::string_view line)
        {
            constexpr std::string_view kPrefix = "diff --git ";
            if (!StartsWith(line, kPrefix))
            {
                return {};
            }
            const std::string_view rest = line.substr(kPrefix.size());
            if (!rest.empty() && rest.front() == '"')
            {
                std::size_t pos = 0;
                (void)NextDiffHeaderToken(rest, pos);
                const std::string second = NextDiffHeaderToken(rest, pos);
                return StripDiffPrefix(second);
            }
            // For unquoted paths (which may contain spaces when Git does not
            // quote spaces), locate the ` b/` delimiter from the right.
            const auto marker = rest.rfind(" b/");
            if (marker != std::string_view::npos)
            {
                return std::string{ rest.substr(marker + 3) };
            }
            std::size_t pos = 0;
            (void)NextDiffHeaderToken(rest, pos);
            return StripDiffPrefix(NextDiffHeaderToken(rest, pos));
        }

        struct ParsedHunk final
        {
            std::size_t oldStart = 0;
            std::size_t oldCount = 0;
            std::size_t newStart = 0;
            std::size_t newCount = 0;
        };

        std::optional<ParsedHunk>
        ParseHunkHeader(std::string_view line) noexcept
        {
            constexpr std::string_view kPrefix = "@@ -";
            if (!StartsWith(line, kPrefix))
            {
                return std::nullopt;
            }
            std::size_t pos = kPrefix.size();
            ParsedHunk hunk;
            if (!ParseSize(line, pos, hunk.oldStart))
            {
                return std::nullopt;
            }
            if (pos < line.size() && line[pos] == ',')
            {
                ++pos;
                if (!ParseSize(line, pos, hunk.oldCount))
                {
                    return std::nullopt;
                }
            }
            else
            {
                hunk.oldCount = 1;
            }
            if (pos + 2 > line.size() || line[pos] != ' '
                || line[pos + 1] != '+')
            {
                return std::nullopt;
            }
            pos += 2;
            if (!ParseSize(line, pos, hunk.newStart))
            {
                return std::nullopt;
            }
            if (pos < line.size() && line[pos] == ',')
            {
                ++pos;
                if (!ParseSize(line, pos, hunk.newCount))
                {
                    return std::nullopt;
                }
            }
            else
            {
                hunk.newCount = 1;
            }
            if (pos + 3 > line.size() || line.substr(pos, 3) != " @@")
            {
                return std::nullopt;
            }
            return hunk;
        }

        void
        RecordHunkRange(std::vector<std::size_t> &target,
                        std::size_t start,
                        std::size_t count,
                        bool &wholeFile)
        {
            if (count > kMaxHunkLines)
            {
                wholeFile = true;
                return;
            }
            if (count == 0)
            {
                // Pure insertion or deletion: anchor the immediately
                // surrounding lines so coverage maps captured before or after
                // the edit still match tests executing across the edit point.
                if (start > 0)
                {
                    target.push_back(start);
                }
                target.push_back(start + 1);
                return;
            }
            const std::size_t begin = start == 0 ? 1 : start;
            for (std::size_t offset = 0; offset < count; ++offset)
            {
                target.push_back(begin + offset);
            }
        }

        /// Counts common elements between two sorted line lists in linear time.
        std::size_t
        CountSortedIntersection(const std::vector<std::size_t> &left,
                                const std::vector<std::size_t> &right) noexcept
        {
            std::size_t count = 0;
            std::size_t leftIndex = 0;
            std::size_t rightIndex = 0;
            while (leftIndex < left.size() && rightIndex < right.size())
            {
                if (left[leftIndex] < right[rightIndex])
                {
                    ++leftIndex;
                }
                else if (right[rightIndex] < left[leftIndex])
                {
                    ++rightIndex;
                }
                else
                {
                    ++count;
                    ++leftIndex;
                    ++rightIndex;
                }
            }
            return count;
        }

        std::optional<std::uint64_t>
        ReadWholeNumber(const JsonValue &value) noexcept
        {
            if (!value.IsNumber())
            {
                return std::nullopt;
            }
            const double number = value.AsNumber();
            if (!std::isfinite(number) || number < 0.0
                || number > std::floor(number) || number > 9007199254740992.0)
            {
                return std::nullopt;
            }
            return static_cast<std::uint64_t>(number);
        }

        std::string
        DisplayFileName(const std::filesystem::path &path)
        {
            const auto name = path.filename();
            return name.empty() ? PathText(path) : PathText(name);
        }
    } // namespace

    void
    CoverageImpactMap::AddTest(TestCoverageEntry entry)
    {
        for (auto &file : entry.files)
        {
            SortAndUnique(file.lines);
        }
        const auto existing = indexByName_.find(entry.name);
        if (existing == indexByName_.end())
        {
            const std::size_t index = tests_.size();
            indexByName_.emplace(entry.name, index);
            tests_.push_back(std::move(entry));
            return;
        }
        TestCoverageEntry &target = tests_[existing->second];
        for (auto &incoming : entry.files)
        {
            const auto found
                = std::find_if(target.files.begin(),
                               target.files.end(),
                               [&](const CoveredFileLines &current) {
                                   return current.file == incoming.file;
                               });
            if (found == target.files.end())
            {
                target.files.push_back(std::move(incoming));
            }
            else
            {
                found->lines.insert(found->lines.end(),
                                    incoming.lines.begin(),
                                    incoming.lines.end());
                SortAndUnique(found->lines);
            }
        }
    }

    const TestCoverageEntry *
    CoverageImpactMap::FindTest(const std::string &testName) const noexcept
    {
        const auto found = indexByName_.find(testName);
        if (found == indexByName_.end())
        {
            return nullptr;
        }
        return &tests_[found->second];
    }

    std::vector<ChangedFileLines>
    ParseUnifiedDiff(std::string_view diffText,
                     const std::filesystem::path &repoRoot)
    {
        std::vector<ChangedFileLines> results;
        std::map<std::string, std::size_t> indexByPath;

        struct Block final
        {
            bool active = false;
            std::string oldPath;
            std::string newPath;
            std::string fallbackPath;
            std::vector<std::size_t> oldLines;
            std::vector<std::size_t> newLines;
            bool wholeFile = false;
        };

        Block current;
        const auto flush = [&] {
            if (!current.active)
            {
                return;
            }
            std::string chosen;
            if (!current.newPath.empty())
            {
                chosen = current.newPath;
            }
            else if (!current.oldPath.empty())
            {
                chosen = current.oldPath;
            }
            else
            {
                chosen = current.fallbackPath;
            }
            if (!chosen.empty()
                && (current.wholeFile || !current.oldLines.empty()
                    || !current.newLines.empty()))
            {
                const auto found = indexByPath.find(chosen);
                if (found == indexByPath.end())
                {
                    ChangedFileLines entry;
                    const std::filesystem::path relative{ chosen };
                    entry.file = (repoRoot.empty() || relative.is_absolute())
                                     ? relative
                                     : (repoRoot / relative);
                    entry.oldLines = std::move(current.oldLines);
                    entry.newLines = std::move(current.newLines);
                    entry.wholeFile = current.wholeFile;
                    SortAndUnique(entry.oldLines);
                    SortAndUnique(entry.newLines);
                    indexByPath.emplace(chosen, results.size());
                    results.push_back(std::move(entry));
                }
                else
                {
                    ChangedFileLines &entry = results[found->second];
                    entry.oldLines.insert(entry.oldLines.end(),
                                          current.oldLines.begin(),
                                          current.oldLines.end());
                    entry.newLines.insert(entry.newLines.end(),
                                          current.newLines.begin(),
                                          current.newLines.end());
                    entry.wholeFile = entry.wholeFile || current.wholeFile;
                    SortAndUnique(entry.oldLines);
                    SortAndUnique(entry.newLines);
                }
            }
            current = Block{};
        };

        std::size_t start = 0;
        std::size_t hunkOldRemaining = 0;
        std::size_t hunkNewRemaining = 0;
        while (start < diffText.size())
        {
            auto end = diffText.find('\n', start);
            if (end == std::string_view::npos)
            {
                end = diffText.size();
            }
            std::string_view line = diffText.substr(start, end - start);
            if (!line.empty() && line.back() == '\r')
            {
                line.remove_suffix(1);
            }
            start = end < diffText.size() ? end + 1 : end;

            // Consume hunk body lines before inspecting file headers so diff
            // content such as Markdown `---` or embedded `diff --git` lines
            // cannot spoof file headers.
            if (hunkOldRemaining > 0 || hunkNewRemaining > 0)
            {
                if (StartsWith(line, "\\ "))
                {
                    continue;
                }
                if (!line.empty() && line.front() == '-'
                    && hunkOldRemaining > 0)
                {
                    --hunkOldRemaining;
                    continue;
                }
                if (!line.empty() && line.front() == '+'
                    && hunkNewRemaining > 0)
                {
                    --hunkNewRemaining;
                    continue;
                }
                if (!line.empty() && line.front() == ' ' && hunkOldRemaining > 0
                    && hunkNewRemaining > 0)
                {
                    --hunkOldRemaining;
                    --hunkNewRemaining;
                    continue;
                }
                hunkOldRemaining = 0;
                hunkNewRemaining = 0;
            }

            if (StartsWith(line, "diff --git "))
            {
                flush();
                current.active = true;
                current.fallbackPath = ParseDiffGitDestination(line);
                continue;
            }
            if (StartsWith(line, "--- "))
            {
                if (!current.active)
                {
                    current.active = true;
                }
                current.oldPath
                    = StripDiffPrefix(UnquoteGitPath(line.substr(4)));
                continue;
            }
            if (StartsWith(line, "+++ "))
            {
                if (!current.active)
                {
                    current.active = true;
                }
                current.newPath
                    = StripDiffPrefix(UnquoteGitPath(line.substr(4)));
                continue;
            }
            if (StartsWith(line, "Binary files ")
                || StartsWith(line, "GIT binary patch"))
            {
                if (current.active)
                {
                    current.wholeFile = true;
                }
                continue;
            }
            if (StartsWith(line, "@@ -"))
            {
                if (const auto hunk = ParseHunkHeader(line))
                {
                    RecordHunkRange(current.oldLines,
                                    hunk->oldStart,
                                    hunk->oldCount,
                                    current.wholeFile);
                    RecordHunkRange(current.newLines,
                                    hunk->newStart,
                                    hunk->newCount,
                                    current.wholeFile);
                    hunkOldRemaining = hunk->oldCount;
                    hunkNewRemaining = hunk->newCount;
                }
            }
        }
        flush();
        return results;
    }

    CoverageMapLoadResult
    LoadCoverageImpactMap(const std::filesystem::path &path)
    {
        if (path.empty())
        {
            return LoadFailure(
                "--coverage-map needs a coverage.json file or directory");
        }
        std::filesystem::path file = path;
        std::error_code error;
        if (std::filesystem::is_directory(file, error) && !error)
        {
            file /= "coverage.json";
        }
        auto text = ReadFile(file);
        if (!text)
        {
            return LoadFailure(text.GetError().Message());
        }
        auto parsed = ParseJson(*text);
        if (!parsed)
        {
            return LoadFailure(file, parsed.GetError().Message());
        }
        if (!parsed->IsObject())
        {
            return LoadFailure(file, "coverage map is not a JSON object");
        }
        const auto version = ReadWholeNumber((*parsed)["version"]);
        if (!version || *version != kCoverageMapVersion)
        {
            return LoadFailure(file, "coverage map must have \"version\": 1");
        }
        const JsonValue &tests = (*parsed)["tests"];
        if (!tests.IsArray())
        {
            return LoadFailure(file,
                               "coverage map is missing a \"tests\" array");
        }

        CoverageMapLoadResult result;
        for (const auto &testJson : tests.Items())
        {
            if (!testJson.IsObject())
            {
                return LoadFailure(
                    file,
                    "every entry in \"tests\" must be an object");
            }
            const JsonValue &nameValue = testJson["name"];
            if (!nameValue.IsString() || nameValue.AsString().empty())
            {
                return LoadFailure(file,
                                   "a test entry in the coverage map is "
                                   "missing its \"name\"");
            }
            TestCoverageEntry entry;
            entry.name = nameValue.AsString();
            const JsonValue &filesJson = testJson["files"];
            if (!filesJson.IsNull())
            {
                if (!filesJson.IsArray())
                {
                    return LoadFailure(file,
                                       "\"files\" of test '" + entry.name
                                           + "' must be an array");
                }
                for (const auto &fileJson : filesJson.Items())
                {
                    if (!fileJson.IsObject())
                    {
                        return LoadFailure(file,
                                           "every file entry of test '"
                                               + entry.name
                                               + "' must be an object");
                    }
                    const JsonValue &filePath = fileJson["file"];
                    if (!filePath.IsString() || filePath.AsString().empty())
                    {
                        continue;
                    }
                    CoveredFileLines covered;
                    covered.file = std::filesystem::path{ filePath.AsString() };
                    const JsonValue &linesJson = fileJson["lines"];
                    if (!linesJson.IsNull())
                    {
                        if (!linesJson.IsArray())
                        {
                            return LoadFailure(file,
                                               "\"lines\" in '"
                                                   + filePath.AsString()
                                                   + "' must be an array");
                        }
                        covered.lines.reserve(linesJson.Items().size());
                        for (const auto &lineJson : linesJson.Items())
                        {
                            const auto number = ReadWholeNumber(lineJson);
                            if (!number || *number == 0)
                            {
                                return LoadFailure(
                                    file,
                                    "line numbers in '" + filePath.AsString()
                                        + "' must be positive integers");
                            }
                            covered.lines.push_back(
                                static_cast<std::size_t>(*number));
                        }
                    }
                    entry.files.push_back(std::move(covered));
                }
            }
            result.map.AddTest(std::move(entry));
        }
        return result;
    }

    ImpactMatch
    EvaluateTestImpact(const TestCoverageEntry &coverage,
                       const std::vector<ChangedFileLines> &changedFiles)
    {
        ImpactMatch match;
        for (const auto &changed : changedFiles)
        {
            std::size_t fileHits = 0;
            bool fileWholeFallback = false;
            for (const auto &covered : coverage.files)
            {
                if (covered.lines.empty()
                    || !SameSourceFile(changed.file, covered.file))
                {
                    continue;
                }
                if (changed.wholeFile)
                {
                    fileWholeFallback = true;
                    continue;
                }
                const std::size_t oldHits
                    = CountSortedIntersection(covered.lines, changed.oldLines);
                const std::size_t newHits
                    = CountSortedIntersection(covered.lines, changed.newLines);
                fileHits = std::max({ fileHits, oldHits, newHits });
            }
            if (fileHits > 0 || fileWholeFallback)
            {
                match.changedLinesHit += fileHits;
                match.changedFilesHit += 1;
                if (fileHits == 0 && fileWholeFallback)
                {
                    match.wholeFileFallback = true;
                }
                if (match.matchedFile.empty())
                {
                    match.matchedFile = changed.file;
                }
            }
        }
        return match;
    }

    std::string
    FormatImpactReason(const ImpactMatch &impact)
    {
        if (!impact.Impacted())
        {
            return {};
        }
        const std::string fileName = DisplayFileName(impact.matchedFile);
        std::string reason;
        if (impact.changedLinesHit > 0)
        {
            reason = "covers " + std::to_string(impact.changedLinesHit)
                     + " changed line(s) in " + fileName;
        }
        else
        {
            reason = "covers changed file " + fileName;
        }
        if (impact.changedFilesHit > 1)
        {
            reason += " and " + std::to_string(impact.changedFilesHit - 1)
                      + " other file(s)";
        }
        return reason;
    }

    double
    EffectiveFailureProbability(double historicalProbability,
                                const ImpactMatch &impact,
                                bool sourceFileChanged) noexcept
    {
        const double historical = std::clamp(historicalProbability, 0.0, 1.0);
        double changePrior = 0.0;
        if (impact.changedLinesHit > 0)
        {
            const auto lines = static_cast<double>(impact.changedLinesHit);
            // Monotonic in covered changed lines: 0.66 for 1 line up to ~0.90.
            changePrior = 0.60 + 0.30 * (lines / (lines + 4.0));
        }
        else if (impact.wholeFileFallback || sourceFileChanged)
        {
            changePrior = 0.55;
        }
        else
        {
            return historical;
        }
        return 1.0 - (1.0 - historical) * (1.0 - changePrior);
    }

    double
    PrioritizationScore(double effectiveProbability,
                        std::int64_t predictedMicroseconds) noexcept
    {
        const double seconds
            = std::max(0.05, static_cast<double>(predictedMicroseconds) / 1e6);
        return effectiveProbability / seconds;
    }

    std::string
    FormatSelectionSummary(const SelectionSummary &summary)
    {
        std::string note = "--select=" + summary.selectionMode + ": selected "
                           + std::to_string(summary.selected) + " of "
                           + std::to_string(summary.candidates) + " test(s)";
        std::vector<std::string> parts;
        if (summary.byCoverage > 0)
        {
            parts.push_back(std::to_string(summary.byCoverage)
                            + " covering changed lines");
        }
        if (summary.bySourceFile > 0)
        {
            parts.push_back(std::to_string(summary.bySourceFile)
                            + " in changed source file(s)");
        }
        if (summary.byHistory > 0)
        {
            parts.push_back(std::to_string(summary.byHistory)
                            + " from history");
        }
        if (summary.byDependency > 0)
        {
            parts.push_back(std::to_string(summary.byDependency)
                            + " as dependencies");
        }
        if (!parts.empty())
        {
            note += " (";
            for (std::size_t index = 0; index < parts.size(); ++index)
            {
                if (index > 0)
                {
                    note += ", ";
                }
                note += parts[index];
            }
            note += ')';
        }
        note += "; pass --select=all for a full run";
        return note;
    }

    std::string
    FormatPrioritizationSummary(std::size_t prioritizedByImpact,
                                std::size_t totalTests)
    {
        return "--coverage-map: prioritized "
               + std::to_string(prioritizedByImpact) + " of "
               + std::to_string(totalTests)
               + " test(s) impacted by Git changes first";
    }
} // namespace Canonique::Catch3::Runner
