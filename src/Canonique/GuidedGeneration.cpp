// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/Detail/PathText.hpp>
#include <Canonique/Catch3/GuidedGeneration.hpp>
#include <Progmasoft/Catch3/Random.hpp>
#include <Progmasoft/Runner/Files.hpp>
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <limits>
#include <numeric>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

namespace Canonique::Catch3
{
    namespace
    {
        using Detail::GuidedMutantProbe;
        using Detail::GuidedMutantProbeResult;
        using Detail::GuidedTrialOutcome;
        using Detail::GuidedTrialRunner;
        using Detail::PathText;
        using Progmasoft::Catch3::ChoiceSource;
        using Progmasoft::Catch3::Detail::DecodeChoices;
        using Progmasoft::Catch3::Detail::EncodeChoices;
        using Progmasoft::Catch3::Detail::ShrinkChoices;
        using Progmasoft::Catch3::Detail::TrialVerdict;
        using Progmasoft::Catch3::Random;
        using Progmasoft::Catch3::Runner::FileLock;
        using Progmasoft::Catch3::Runner::WriteFileAtomically;

        thread_local std::vector<std::uint64_t> *gActiveCoverageBuffer
            = nullptr;

        constexpr std::uint64_t kFnvOffsetBasis = 0xCBF29CE484222325ULL;
        constexpr std::uint64_t kFnvPrime = 0x100000001B3ULL;

        std::uint64_t
        Fnv1a64(std::string_view text) noexcept
        {
            std::uint64_t hash = kFnvOffsetBasis;
            for (const char ch : text)
            {
                hash ^= static_cast<unsigned char>(ch);
                hash *= kFnvPrime;
            }
            return hash;
        }

        std::string
        HashPropertyName(std::string_view name)
        {
            std::ostringstream out;
            out << std::hex << Fnv1a64(name);
            return out.str();
        }

        std::string
        ReadEnvVar(const char *name)
        {
#if defined(_WIN32)
            char *value = nullptr;
            std::size_t length = 0;
            if (_dupenv_s(&value, &length, name) != 0 || value == nullptr)
            {
                return {};
            }
            std::string result(value);
            std::free(value);
            return result;
#else
            const char *value = std::getenv(name);
            return value == nullptr ? std::string{} : std::string{ value };
#endif
        }

        std::filesystem::path
        ResolveDatabaseDir(const GuidedGenerationOptions &options)
        {
            if (!options.databasePath.empty())
            {
                return options.databasePath;
            }
            const std::string env = ReadEnvVar("CATCH3_PROPERTY_DATABASE");
            return env.empty() ? std::filesystem::path{}
                               : std::filesystem::path{ env };
        }

        std::string
        EffectiveName(const GuidedGenerationOptions &options)
        {
            return options.name.empty() ? std::string{ "unnamed guided target" }
                                        : options.name;
        }

        std::filesystem::path
        CorpusFilePath(const std::filesystem::path &databaseDir,
                       std::string_view name)
        {
            return databaseDir / (HashPropertyName(name) + ".corpus.txt");
        }

        std::filesystem::path
        FailureFilePath(const std::filesystem::path &databaseDir,
                        std::string_view name)
        {
            return databaseDir / (HashPropertyName(name) + ".txt");
        }

        bool
        ReadTokenFile(const std::filesystem::path &file,
                      std::vector<std::string> &tokens,
                      std::set<std::string> &seen,
                      std::string &errorOut)
        {
            std::error_code statusError;
            const auto status = std::filesystem::status(file, statusError);
            if (statusError
                && statusError != std::errc::no_such_file_or_directory)
            {
                errorOut = "failed to inspect token file '" + PathText(file)
                           + "': " + statusError.message();
                return false;
            }
            if (!std::filesystem::exists(status))
            {
                return true;
            }
            if (!std::filesystem::is_regular_file(status))
            {
                errorOut = "token path '" + PathText(file)
                           + "' is not a regular file";
                return false;
            }
            std::ifstream input(file);
            if (!input.is_open())
            {
                errorOut = "failed to open token file '" + PathText(file) + "'";
                return false;
            }
            std::string line;
            while (std::getline(input, line))
            {
                if (!line.empty() && line.back() == '\r')
                {
                    line.pop_back();
                }
                if (!line.empty() && seen.insert(line).second)
                {
                    tokens.push_back(std::move(line));
                }
            }
            if (input.bad() || (!input.eof() && input.fail()))
            {
                errorOut = "failed while reading token file '" + PathText(file)
                           + "'";
                return false;
            }
            return true;
        }

        bool
        AppendTokensAtomically(const std::filesystem::path &file,
                               const std::vector<std::string> &newTokens,
                               std::string &errorOut)
        {
            if (newTokens.empty())
            {
                return true;
            }
            std::error_code dirError;
            if (!file.parent_path().empty())
            {
                std::filesystem::create_directories(file.parent_path(),
                                                    dirError);
                if (dirError)
                {
                    errorOut = "failed to create database directory '"
                               + PathText(file.parent_path())
                               + "': " + dirError.message();
                    return false;
                }
            }
            const FileLock lock(file,
                                std::chrono::seconds(2),
                                std::chrono::seconds(10));
            if (!lock.Held())
            {
                errorOut = "timed out acquiring sidecar lock for '"
                           + PathText(file) + "'";
                return false;
            }
            std::vector<std::string> merged;
            std::set<std::string> seen;
            if (!ReadTokenFile(file, merged, seen, errorOut))
            {
                return false;
            }
            std::copy_if(newTokens.begin(),
                         newTokens.end(),
                         std::back_inserter(merged),
                         [&seen](const std::string &token) {
                             return !token.empty() && seen.insert(token).second;
                         });
            std::string payload;
            for (const auto &token : merged)
            {
                payload += token;
                payload.push_back('\n');
            }
            const auto wrote = WriteFileAtomically(file, payload);
            if (!wrote)
            {
                errorOut = wrote.GetError().Message();
                return false;
            }
            return true;
        }

        void
        MergeCoveragePoints(std::vector<std::uint64_t> &base,
                            const std::vector<std::uint64_t> &extra)
        {
            if (extra.empty())
            {
                return;
            }
            base.insert(base.end(), extra.begin(), extra.end());
            std::sort(base.begin(), base.end());
            base.erase(std::unique(base.begin(), base.end()), base.end());
        }

        std::vector<std::uint64_t>
        ExtractNovelPoints(const std::vector<std::uint64_t> &points,
                           const std::set<std::uint64_t> &known)
        {
            std::vector<std::uint64_t> novel;
            std::copy_if(points.begin(),
                         points.end(),
                         std::back_inserter(novel),
                         [&known](std::uint64_t point) {
                             return known.find(point) == known.end();
                         });
            return novel;
        }

        bool
        ContainsAnyPoint(const std::vector<std::uint64_t> &haystack,
                         const std::vector<std::uint64_t> &needles) noexcept
        {
            return std::any_of(needles.begin(),
                               needles.end(),
                               [&haystack](std::uint64_t needle) {
                                   return std::binary_search(haystack.begin(),
                                                             haystack.end(),
                                                             needle);
                               });
        }

        struct CorpusEntry final
        {
            std::vector<std::uint64_t> choices;
            std::size_t size = 100;
            std::size_t energy = 4;
        };

        /// Applies one coverage-guided fuzzer mutation operator to a choice
        /// sequence drawn from the active corpus.
        std::vector<std::uint64_t>
        MutateChoiceSequence(const std::vector<CorpusEntry> &corpus,
                             std::size_t parentIndex,
                             Random &random)
        {
            auto candidate = corpus[parentIndex].choices;
            if (candidate.empty())
            {
                candidate.push_back(random.Below(64));
                return candidate;
            }

            const std::size_t mutations
                = random.Below(2) == 0
                      ? 1U
                      : 1U + static_cast<std::size_t>(random.Below(3));
            for (std::size_t step = 0; step < mutations && !candidate.empty();
                 ++step)
            {
                const std::size_t idx
                    = static_cast<std::size_t>(random.Below(candidate.size()));
                const std::uint64_t op = random.Below(9);
                switch (op)
                {
                    case 0:
                    case 1:
                    {
                        // Small arithmetic delta (favours fine +/-1..4 nudges).
                        const std::uint64_t delta
                            = op == 0 ? (1U + random.Below(4))
                                      : (1U + random.Below(16));
                        if (random.Below(2) == 0)
                        {
                            candidate[idx] += delta;
                        }
                        else
                        {
                            candidate[idx] = candidate[idx] > delta
                                                 ? candidate[idx] - delta
                                                 : 0U;
                        }
                        break;
                    }
                    case 2:
                    {
                        // Single-bit flip in the low 32 bits.
                        const unsigned shift
                            = static_cast<unsigned>(random.Below(32));
                        candidate[idx] ^= (std::uint64_t{ 1 } << shift);
                        break;
                    }
                    case 3:
                    {
                        // Scale up or halve.
                        candidate[idx] = random.Below(2) == 0
                                             ? candidate[idx] * 2U + 1U
                                             : candidate[idx] / 2U;
                        break;
                    }
                    case 4:
                    {
                        // Edge-value substitution.
                        constexpr std::array<std::uint64_t, 7> kEdges = {
                            0U,
                            1U,
                            2U,
                            127U,
                            255U,
                            65535U,
                            std::numeric_limits<std::uint32_t>::max(),
                        };
                        candidate[idx] = kEdges[static_cast<std::size_t>(
                            random.Below(kEdges.size()))];
                        break;
                    }
                    case 5:
                    {
                        // Insert a new choice.
                        if (candidate.size() < 256U)
                        {
                            const std::uint64_t value = random.Below(2) == 0
                                                            ? random.Below(256)
                                                            : random.Next();
                            candidate.insert(
                                candidate.begin()
                                    + static_cast<std::ptrdiff_t>(idx),
                                value);
                        }
                        break;
                    }
                    case 6:
                    {
                        // Delete a choice when more than one exists.
                        if (candidate.size() > 1U)
                        {
                            candidate.erase(candidate.begin()
                                            + static_cast<std::ptrdiff_t>(idx));
                        }
                        break;
                    }
                    case 7:
                    {
                        // Duplicate one element.
                        if (candidate.size() < 256U)
                        {
                            const std::uint64_t copy = candidate[idx];
                            candidate.insert(
                                candidate.begin()
                                    + static_cast<std::ptrdiff_t>(idx),
                                copy);
                        }
                        break;
                    }
                    default:
                    {
                        // Two-parent crossover or fresh random value.
                        if (corpus.size() >= 2U)
                        {
                            const std::size_t otherIndex
                                = static_cast<std::size_t>(
                                    random.Below(corpus.size()));
                            const auto &other = corpus[otherIndex].choices;
                            if (!other.empty())
                            {
                                const std::size_t splitA = idx;
                                const std::size_t splitB
                                    = static_cast<std::size_t>(
                                        random.Below(other.size()));
                                std::vector<std::uint64_t> spliced(
                                    candidate.begin(),
                                    candidate.begin()
                                        + static_cast<std::ptrdiff_t>(splitA));
                                spliced.insert(
                                    spliced.end(),
                                    other.begin()
                                        + static_cast<std::ptrdiff_t>(splitB),
                                    other.end());
                                if (!spliced.empty() && spliced.size() <= 256U)
                                {
                                    candidate = std::move(spliced);
                                    break;
                                }
                            }
                        }
                        candidate[idx] = random.Next();
                        break;
                    }
                }
            }
            return candidate;
        }

        std::size_t
        PickCorpusParent(const std::vector<CorpusEntry> &corpus, Random &random)
        {
            const std::uint64_t totalWeight = std::accumulate(
                corpus.begin(),
                corpus.end(),
                std::uint64_t{ 0 },
                [](std::uint64_t sum, const CorpusEntry &entry) {
                    return sum + std::max<std::size_t>(1U, entry.energy);
                });
            std::uint64_t pick = random.Below(totalWeight);
            for (std::size_t index = 0; index < corpus.size(); ++index)
            {
                const std::uint64_t weight
                    = std::max<std::size_t>(1U, corpus[index].energy);
                if (pick < weight)
                {
                    return index;
                }
                pick -= weight;
            }
            return corpus.size() - 1U;
        }

        void
        AddToCorpus(std::vector<CorpusEntry> &corpus,
                    std::size_t maxCorpusSize,
                    std::vector<std::uint64_t> choices,
                    std::size_t size,
                    std::size_t energy)
        {
            if (maxCorpusSize == 0)
            {
                return;
            }
            if (corpus.size() >= maxCorpusSize)
            {
                // Replace the lowest-energy entry to keep the corpus bounded.
                const auto lowest = std::min_element(
                    corpus.begin(),
                    corpus.end(),
                    [](const CorpusEntry &lhs, const CorpusEntry &rhs) {
                        return lhs.energy < rhs.energy;
                    });
                *lowest = { std::move(choices), size, energy };
                return;
            }
            corpus.push_back({ std::move(choices), size, energy });
        }

        struct CoverageEngineState final
        {
            GuidedGenerationReport report;
            std::set<std::uint64_t> knownCoverage;
            std::vector<CorpusEntry> corpus;
            std::set<std::string> recordedTokens;
            std::vector<std::string> newCorpusTokens;
            std::vector<std::string> newFailureTokens;
        };

        void
        RecordCoverageExample(CoverageEngineState &state,
                              ExampleOrigin origin,
                              std::size_t size,
                              const std::vector<std::uint64_t> &choices,
                              std::string reason,
                              std::string description,
                              std::vector<std::uint64_t> novel,
                              std::size_t shrinkSteps,
                              bool isFailure)
        {
            const std::string token = EncodeChoices(size, choices);
            if (!state.recordedTokens.insert(token).second)
            {
                return;
            }
            GeneratedExample example;
            example.id
                = "g" + std::to_string(state.report.examples.size() + 1U);
            example.origin = origin;
            example.reason = std::move(reason);
            example.replayToken = token;
            example.inputDescription = std::move(description);
            example.newCoveragePoints = std::move(novel);
            example.shrinkSteps = shrinkSteps;
            state.report.examples.push_back(std::move(example));
            if (origin != ExampleOrigin::kHistorySeed)
            {
                state.newCorpusTokens.push_back(token);
            }
            if (isFailure)
            {
                state.newFailureTokens.push_back(token);
            }
        }

        void
        PersistAndEmitOutputs(const GuidedGenerationOptions &options,
                              const std::filesystem::path &databaseDir,
                              const std::string &effectiveName,
                              const std::vector<std::string> &corpusTokens,
                              const std::vector<std::string> &failureTokens,
                              GuidedGenerationReport &report)
        {
            if (options.persistToDatabase && !databaseDir.empty())
            {
                std::string dbError;
                if (!corpusTokens.empty())
                {
                    if (SaveGuidedCorpusTokens(databaseDir,
                                               effectiveName,
                                               corpusTokens,
                                               dbError))
                    {
                        report.tokensPersisted += corpusTokens.size();
                    }
                    else
                    {
                        report.errors.push_back(dbError);
                    }
                }
                if (!failureTokens.empty())
                {
                    if (!AppendTokensAtomically(
                            FailureFilePath(databaseDir, effectiveName),
                            failureTokens,
                            dbError))
                    {
                        report.errors.push_back(dbError);
                    }
                }
            }
            if (!options.outputTestFile.empty() && report.errors.empty()
                && !report.examples.empty())
            {
                std::string writeError;
                if (!WriteGeneratedTestFile(options.outputTestFile,
                                            report,
                                            options,
                                            writeError))
                {
                    report.errors.push_back(writeError);
                }
            }
        }
    } // namespace

    std::uint64_t
    MakeCoveragePointId(std::string_view file,
                        std::size_t line,
                        std::uint64_t tag) noexcept
    {
        std::uint64_t hash = Fnv1a64(file);
        hash ^= static_cast<std::uint64_t>(line) + 0x9E3779B97F4A7C15ULL
                + (hash << 6U) + (hash >> 2U);
        hash ^= tag + 0x9E3779B97F4A7C15ULL + (hash << 6U) + (hash >> 2U);
        return hash;
    }

    void
    RecordCoveragePoint(std::uint64_t pointId) noexcept
    {
        if (gActiveCoverageBuffer != nullptr)
        {
            gActiveCoverageBuffer->push_back(pointId);
        }
    }

    bool
    RecordCoverageBranch(std::string_view file,
                         std::size_t line,
                         bool taken) noexcept
    {
        if (gActiveCoverageBuffer != nullptr)
        {
            gActiveCoverageBuffer->push_back(
                MakeCoveragePointId(file, line, taken ? 1U : 2U));
        }
        return taken;
    }

    CoverageTraceScope::CoverageTraceScope()
        : previous_{ gActiveCoverageBuffer }
    {
        gActiveCoverageBuffer = &points_;
    }

    CoverageTraceScope::~CoverageTraceScope()
    {
        gActiveCoverageBuffer = previous_;
    }

    std::vector<std::uint64_t>
    CoverageTraceScope::TakePoints()
    {
        std::sort(points_.begin(), points_.end());
        points_.erase(std::unique(points_.begin(), points_.end()),
                      points_.end());
        std::vector<std::uint64_t> result;
        result.swap(points_);
        return result;
    }

    std::string_view
    ExampleOriginName(ExampleOrigin origin) noexcept
    {
        switch (origin)
        {
            case ExampleOrigin::kHistorySeed:
                return "history";
            case ExampleOrigin::kCoverage:
                return "coverage";
            case ExampleOrigin::kMutation:
                return "mutation";
            case ExampleOrigin::kFailure:
                return "failure";
        }
        return "unknown";
    }

    std::vector<std::string>
    LoadGuidedCorpusTokens(const std::filesystem::path &databaseDir,
                           std::string_view name)
    {
        std::vector<std::string> tokens;
        if (databaseDir.empty())
        {
            return tokens;
        }
        std::set<std::string> seen;
        std::string ignoredError;
        (void)ReadTokenFile(CorpusFilePath(databaseDir, name),
                            tokens,
                            seen,
                            ignoredError);
        ignoredError.clear();
        (void)ReadTokenFile(FailureFilePath(databaseDir, name),
                            tokens,
                            seen,
                            ignoredError);
        return tokens;
    }

    bool
    SaveGuidedCorpusTokens(const std::filesystem::path &databaseDir,
                           std::string_view name,
                           const std::vector<std::string> &tokens,
                           std::string &errorOut)
    {
        if (databaseDir.empty())
        {
            errorOut = "guided corpus database directory cannot be empty";
            return false;
        }
        return AppendTokensAtomically(CorpusFilePath(databaseDir, name),
                                      tokens,
                                      errorOut);
    }

    namespace Detail
    {
        GuidedGenerationReport
        RunCoverageGuidedEngine(const GuidedGenerationOptions &options,
                                const GuidedTrialRunner &runner)
        {
            CoverageEngineState state;
            auto &report = state.report;
            report.name = EffectiveName(options);

            const auto databaseDir = ResolveDatabaseDir(options);
            auto &knownCoverage = state.knownCoverage;
            auto &corpus = state.corpus;

            const auto executeSource
                = [&](ChoiceSource source,
                      bool describe,
                      std::vector<std::uint64_t> &consumedOut) {
                      auto outcome = runner(source, describe);
                      consumedOut = source.Choices();
                      if (options.externalCoverageCollector)
                      {
                          MergeCoveragePoints(
                              outcome.coveragePoints,
                              options.externalCoverageCollector());
                      }
                      return outcome;
                  };

            // Phase 1: Incremental seeding from example database.
            if (!databaseDir.empty())
            {
                const auto seedTokens
                    = LoadGuidedCorpusTokens(databaseDir, report.name);
                for (const auto &token : seedTokens)
                {
                    const auto decoded = DecodeChoices(token);
                    if (!decoded.has_value())
                    {
                        continue;
                    }
                    ++report.historySeedsLoaded;
                    std::vector<std::uint64_t> consumed;
                    auto outcome = executeSource(
                        ChoiceSource(decoded->Choices, decoded->Size),
                        true,
                        consumed);
                    if (outcome.verdict == TrialVerdict::kErrored)
                    {
                        report.errors.push_back(
                            outcome.reason.empty()
                                ? std::string{ "generator error while "
                                               "replaying history seed" }
                                : outcome.reason);
                        break;
                    }
                    if (outcome.verdict == TrialVerdict::kDiscarded
                        || outcome.verdict == TrialVerdict::kInvalid)
                    {
                        continue;
                    }
                    auto novel = ExtractNovelPoints(outcome.coveragePoints,
                                                    knownCoverage);
                    knownCoverage.insert(novel.begin(), novel.end());
                    AddToCorpus(corpus,
                                options.maxCorpusSize,
                                consumed,
                                decoded->Size,
                                4U + novel.size() * 2U);
                    if (!novel.empty()
                        || outcome.verdict == TrialVerdict::kFailed)
                    {
                        RecordCoverageExample(
                            state,
                            outcome.verdict == TrialVerdict::kFailed
                                ? ExampleOrigin::kFailure
                                : ExampleOrigin::kHistorySeed,
                            decoded->Size,
                            consumed,
                            outcome.verdict == TrialVerdict::kFailed
                                ? outcome.reason
                                : "seeded from example database",
                            std::move(outcome.description),
                            std::move(novel),
                            0,
                            outcome.verdict == TrialVerdict::kFailed);
                    }
                }
            }

            // Phase 2: Coverage-guided exploration + choice-sequence mutation.
            Random random(options.seed);
            const std::size_t maxDiscards
                = std::max<std::size_t>(1U, options.maxIterations)
                  * std::max<std::size_t>(1U, options.maxDiscardRatio);
            std::size_t attempt = 0;

            while (report.errors.empty()
                   && report.iterationsRun < options.maxIterations
                   && report.discarded <= maxDiscards)
            {
                const bool useCorpusMutation
                    = !corpus.empty() && (random.Below(4) != 0);
                std::size_t trialSize = 100;
                std::size_t parentIndex = 0;
                std::vector<std::uint64_t> consumed;
                GuidedTrialOutcome outcome;

                if (useCorpusMutation)
                {
                    parentIndex = PickCorpusParent(corpus, random);
                    trialSize = corpus[parentIndex].size;
                    const auto mutatedChoices
                        = MutateChoiceSequence(corpus, parentIndex, random);
                    outcome
                        = executeSource(ChoiceSource(mutatedChoices, trialSize),
                                        false,
                                        consumed);
                }
                else
                {
                    const std::uint64_t trialSeed
                        = Random::DeriveSeed(options.seed, attempt);
                    trialSize
                        = options.maxIterations == 0
                              ? 100U
                              : std::min<std::size_t>(
                                    100U,
                                    attempt * 200U / options.maxIterations);
                    outcome = executeSource(ChoiceSource(trialSeed, trialSize),
                                            false,
                                            consumed);
                }
                ++attempt;

                if (outcome.verdict == TrialVerdict::kErrored)
                {
                    report.errors.push_back(outcome.reason);
                    break;
                }
                if (outcome.verdict == TrialVerdict::kDiscarded
                    || outcome.verdict == TrialVerdict::kInvalid)
                {
                    ++report.discarded;
                    continue;
                }
                ++report.iterationsRun;

                if (useCorpusMutation && corpus[parentIndex].energy > 1U)
                {
                    --corpus[parentIndex].energy;
                }

                auto novel
                    = ExtractNovelPoints(outcome.coveragePoints, knownCoverage);
                const bool isFailure = outcome.verdict == TrialVerdict::kFailed;

                if (!isFailure && novel.empty())
                {
                    if (corpus.empty())
                    {
                        AddToCorpus(corpus,
                                    options.maxCorpusSize,
                                    std::move(consumed),
                                    trialSize,
                                    2U);
                    }
                    continue;
                }

                const std::vector<std::uint64_t> preShrinkChoices = consumed;
                std::vector<std::uint64_t> finalChoices = std::move(consumed);
                std::size_t shrinkSteps = 0;
                if (options.shrinkGenerated && options.maxShrinkSteps > 0)
                {
                    const auto &targetNovel = novel;
                    finalChoices = ShrinkChoices(
                        finalChoices,
                        options.maxShrinkSteps,
                        [&](const std::vector<std::uint64_t> &candidate)
                            -> std::optional<std::vector<std::uint64_t>> {
                            std::vector<std::uint64_t> replayConsumed;
                            const auto check = executeSource(
                                ChoiceSource(candidate, trialSize),
                                false,
                                replayConsumed);
                            if (isFailure)
                            {
                                if (check.verdict != TrialVerdict::kFailed)
                                {
                                    return std::nullopt;
                                }
                                return replayConsumed;
                            }
                            if (check.verdict != TrialVerdict::kPassed
                                || !ContainsAnyPoint(check.coveragePoints,
                                                     targetNovel))
                            {
                                return std::nullopt;
                            }
                            return replayConsumed;
                        },
                        shrinkSteps);
                }

                std::vector<std::uint64_t> describedConsumed;
                auto described
                    = executeSource(ChoiceSource(finalChoices, trialSize),
                                    true,
                                    describedConsumed);
                if (!describedConsumed.empty())
                {
                    finalChoices = std::move(describedConsumed);
                }
                if (isFailure)
                {
                    auto shrunkNovel
                        = ExtractNovelPoints(described.coveragePoints,
                                             knownCoverage);
                    knownCoverage.insert(shrunkNovel.begin(),
                                         shrunkNovel.end());
                    AddToCorpus(corpus,
                                options.maxCorpusSize,
                                finalChoices,
                                trialSize,
                                8U);
                    RecordCoverageExample(state,
                                          ExampleOrigin::kFailure,
                                          trialSize,
                                          finalChoices,
                                          described.reason.empty()
                                              ? outcome.reason
                                              : described.reason,
                                          std::move(described.description),
                                          std::move(shrunkNovel),
                                          shrinkSteps,
                                          true);
                }
                else
                {
                    auto confirmedNovel
                        = ExtractNovelPoints(described.coveragePoints,
                                             knownCoverage);
                    if (confirmedNovel.empty())
                    {
                        confirmedNovel = novel;
                    }
                    knownCoverage.insert(confirmedNovel.begin(),
                                         confirmedNovel.end());
                    const std::size_t novelCount = confirmedNovel.size();
                    AddToCorpus(corpus,
                                options.maxCorpusSize,
                                finalChoices,
                                trialSize,
                                6U + novelCount * 2U);
                    RecordCoverageExample(state,
                                          ExampleOrigin::kCoverage,
                                          trialSize,
                                          finalChoices,
                                          "reached "
                                              + std::to_string(novelCount)
                                              + " new coverage point(s)",
                                          std::move(described.description),
                                          std::move(confirmedNovel),
                                          shrinkSteps,
                                          false);
                }

                auto lostNovel = ExtractNovelPoints(novel, knownCoverage);
                if (!lostNovel.empty())
                {
                    std::vector<std::uint64_t> origConsumed;
                    auto origDescribed = executeSource(
                        ChoiceSource(preShrinkChoices, trialSize),
                        true,
                        origConsumed);
                    const auto &keptChoices = origConsumed.empty()
                                                  ? preShrinkChoices
                                                  : origConsumed;
                    auto confirmedLost
                        = ExtractNovelPoints(origDescribed.coveragePoints,
                                             knownCoverage);
                    if (confirmedLost.empty())
                    {
                        confirmedLost = std::move(lostNovel);
                    }
                    knownCoverage.insert(confirmedLost.begin(),
                                         confirmedLost.end());
                    const std::size_t lostCount = confirmedLost.size();
                    AddToCorpus(corpus,
                                options.maxCorpusSize,
                                keptChoices,
                                trialSize,
                                6U + lostCount * 2U);
                    RecordCoverageExample(
                        state,
                        ExampleOrigin::kCoverage,
                        trialSize,
                        keptChoices,
                        "retained " + std::to_string(lostCount)
                            + " coverage point(s) dropped during shrinking",
                        std::move(origDescribed.description),
                        std::move(confirmedLost),
                        0,
                        false);
                }
            }

            if (report.errors.empty() && report.discarded > maxDiscards)
            {
                report.errors.push_back("discard budget exhausted ("
                                        + std::to_string(report.discarded)
                                        + " discarded trials exceeded limit of "
                                        + std::to_string(maxDiscards) + ")");
            }

            report.uniqueCoveragePoints = knownCoverage.size();
            PersistAndEmitOutputs(options,
                                  databaseDir,
                                  report.name,
                                  state.newCorpusTokens,
                                  state.newFailureTokens,
                                  report);
            return std::move(state.report);
        }

        GuidedGenerationReport
        RunMutationGuidedEngine(const GuidedGenerationOptions &options,
                                const std::vector<GuidedMutantProbe> &probes)
        {
            GuidedGenerationReport report;
            report.name = EffectiveName(options);
            report.mutantsTested = probes.size();

            if (probes.empty())
            {
                return report;
            }

            const auto databaseDir = ResolveDatabaseDir(options);
            std::set<std::uint64_t> knownCoverage;
            std::vector<CorpusEntry> corpus;
            std::vector<bool> distinguished(probes.size(), false);
            std::set<std::string> queuedCorpusTokens;
            std::vector<std::string> newCorpusTokens;

            const auto queueCorpusToken = [&](const std::string &token) {
                if (queuedCorpusTokens.insert(token).second)
                {
                    newCorpusTokens.push_back(token);
                }
            };

            const auto evaluateProbe =
                [&](std::size_t probeIndex,
                    ChoiceSource source,
                    bool describe,
                    std::vector<std::uint64_t> &consumedOut) {
                    auto result = probes[probeIndex].evaluate(source, describe);
                    consumedOut = source.Choices();
                    if (options.externalCoverageCollector)
                    {
                        MergeCoveragePoints(
                            result.coveragePoints,
                            options.externalCoverageCollector());
                    }
                    return result;
                };

            const auto recordMutantKill =
                [&](std::size_t probeIndex,
                    std::size_t size,
                    std::vector<std::uint64_t> choices,
                    const std::string &detail,
                    bool persistToken) {
                    std::size_t shrinkSteps = 0;
                    if (options.shrinkGenerated && options.maxShrinkSteps > 0)
                    {
                        choices = ShrinkChoices(
                            choices,
                            options.maxShrinkSteps,
                            [&](const std::vector<std::uint64_t> &candidate)
                                -> std::optional<std::vector<std::uint64_t>> {
                                std::vector<std::uint64_t> replayConsumed;
                                const auto check = evaluateProbe(
                                    probeIndex,
                                    ChoiceSource(candidate, size),
                                    false,
                                    replayConsumed);
                                if (!check.valid || !check.distinguished)
                                {
                                    return std::nullopt;
                                }
                                return replayConsumed;
                            },
                            shrinkSteps);
                    }
                    std::vector<std::uint64_t> describedConsumed;
                    auto described = evaluateProbe(probeIndex,
                                                   ChoiceSource(choices, size),
                                                   true,
                                                   describedConsumed);
                    if (!describedConsumed.empty())
                    {
                        choices = std::move(describedConsumed);
                    }
                    const std::string token = EncodeChoices(size, choices);
                    GeneratedExample example;
                    example.id
                        = "g" + std::to_string(report.examples.size() + 1U);
                    example.origin = ExampleOrigin::kMutation;
                    example.mutantId = probes[probeIndex].id;
                    const std::string &effectiveDetail
                        = described.detail.empty() ? detail : described.detail;
                    example.reason = "distinguished mutant '"
                                     + probes[probeIndex].id + '\'';
                    if (!probes[probeIndex].description.empty())
                    {
                        example.reason
                            += " (" + probes[probeIndex].description + ')';
                    }
                    if (!effectiveDetail.empty())
                    {
                        example.reason += ": " + effectiveDetail;
                    }
                    example.replayToken = token;
                    example.inputDescription = std::move(described.description);
                    example.shrinkSteps = shrinkSteps;
                    report.examples.push_back(std::move(example));
                    distinguished[probeIndex] = true;
                    ++report.mutantsDistinguished;
                    if (persistToken)
                    {
                        queueCorpusToken(token);
                    }
                    AddToCorpus(corpus,
                                options.maxCorpusSize,
                                std::move(choices),
                                size,
                                8U);
                };

            // Phase 1: Replay stored database examples against surviving
            // mutants first.
            if (!databaseDir.empty())
            {
                const auto seedTokens
                    = LoadGuidedCorpusTokens(databaseDir, report.name);
                for (const auto &token : seedTokens)
                {
                    const auto decoded = DecodeChoices(token);
                    if (!decoded.has_value())
                    {
                        continue;
                    }
                    ++report.historySeedsLoaded;
                    bool addedToCorpus = false;
                    for (std::size_t idx = 0; idx < probes.size(); ++idx)
                    {
                        if (distinguished[idx])
                        {
                            continue;
                        }
                        std::vector<std::uint64_t> consumed;
                        const auto probeRes = evaluateProbe(
                            idx,
                            ChoiceSource(decoded->Choices, decoded->Size),
                            false,
                            consumed);
                        if (probeRes.errored)
                        {
                            report.errors.push_back(
                                probeRes.error.empty()
                                    ? std::string{ "generator error while "
                                                   "replaying history seed" }
                                    : probeRes.error);
                            break;
                        }
                        if (!probeRes.valid)
                        {
                            continue;
                        }
                        auto novel = ExtractNovelPoints(probeRes.coveragePoints,
                                                        knownCoverage);
                        knownCoverage.insert(novel.begin(), novel.end());
                        if (!addedToCorpus)
                        {
                            AddToCorpus(corpus,
                                        options.maxCorpusSize,
                                        consumed,
                                        decoded->Size,
                                        4U + novel.size() * 2U);
                            addedToCorpus = true;
                        }
                        if (probeRes.distinguished)
                        {
                            recordMutantKill(idx,
                                             decoded->Size,
                                             std::move(consumed),
                                             probeRes.detail,
                                             false);
                        }
                    }
                    if (!report.errors.empty())
                    {
                        break;
                    }
                }
            }

            // Phase 2: Coverage-guided search for inputs distinguishing each
            // remaining surviving mutant.
            Random random(options.seed ^ 0x5A17D1FFULL);
            const std::size_t maxDiscards
                = std::max<std::size_t>(1U, options.maxIterations)
                  * std::max<std::size_t>(1U, options.maxDiscardRatio);
            std::size_t attempt = 0;

            while (report.errors.empty()
                   && report.iterationsRun < options.maxIterations
                   && report.discarded <= maxDiscards
                   && report.mutantsDistinguished < probes.size())
            {
                std::size_t targetProbe = 0;
                for (std::size_t offset = 0; offset < probes.size(); ++offset)
                {
                    const std::size_t candidate
                        = (attempt + offset) % probes.size();
                    if (!distinguished[candidate])
                    {
                        targetProbe = candidate;
                        break;
                    }
                }

                const bool useCorpusMutation
                    = !corpus.empty() && (random.Below(3) != 0);
                std::size_t trialSize = 100;
                std::size_t parentIndex = 0;
                std::vector<std::uint64_t> consumed;
                GuidedMutantProbeResult probeRes;

                if (useCorpusMutation)
                {
                    parentIndex = PickCorpusParent(corpus, random);
                    trialSize = corpus[parentIndex].size;
                    auto mutated
                        = MutateChoiceSequence(corpus, parentIndex, random);
                    probeRes = evaluateProbe(targetProbe,
                                             ChoiceSource(mutated, trialSize),
                                             false,
                                             consumed);
                }
                else
                {
                    const std::uint64_t trialSeed
                        = Random::DeriveSeed(options.seed, attempt);
                    trialSize
                        = options.maxIterations == 0
                              ? 100U
                              : std::min<std::size_t>(
                                    100U,
                                    attempt * 200U / options.maxIterations);
                    probeRes = evaluateProbe(targetProbe,
                                             ChoiceSource(trialSeed, trialSize),
                                             false,
                                             consumed);
                }
                ++attempt;

                if (probeRes.errored)
                {
                    report.errors.push_back(
                        probeRes.error.empty()
                            ? std::string{ "generator error during "
                                           "mutation-guided search" }
                            : probeRes.error);
                    break;
                }
                if (!probeRes.valid)
                {
                    ++report.discarded;
                    continue;
                }
                ++report.iterationsRun;
                if (useCorpusMutation && corpus[parentIndex].energy > 1U)
                {
                    --corpus[parentIndex].energy;
                }

                auto novel = ExtractNovelPoints(probeRes.coveragePoints,
                                                knownCoverage);
                if (!novel.empty())
                {
                    knownCoverage.insert(novel.begin(), novel.end());
                    AddToCorpus(corpus,
                                options.maxCorpusSize,
                                consumed,
                                trialSize,
                                6U + novel.size() * 2U);
                    if (!probeRes.distinguished)
                    {
                        queueCorpusToken(EncodeChoices(trialSize, consumed));
                    }
                }
                else if (corpus.empty())
                {
                    AddToCorpus(corpus,
                                options.maxCorpusSize,
                                consumed,
                                trialSize,
                                2U);
                }

                if (probeRes.distinguished)
                {
                    recordMutantKill(targetProbe,
                                     trialSize,
                                     std::move(consumed),
                                     probeRes.detail,
                                     true);
                }
            }

            if (report.errors.empty() && report.discarded > maxDiscards)
            {
                report.errors.push_back("discard budget exhausted ("
                                        + std::to_string(report.discarded)
                                        + " discarded trials exceeded limit of "
                                        + std::to_string(maxDiscards) + ")");
            }

            report.uniqueCoveragePoints = knownCoverage.size();
            PersistAndEmitOutputs(options,
                                  databaseDir,
                                  report.name,
                                  newCorpusTokens,
                                  {},
                                  report);
            return report;
        }
    } // namespace Detail
} // namespace Canonique::Catch3
