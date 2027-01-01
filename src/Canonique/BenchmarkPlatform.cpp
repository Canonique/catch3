// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// What a report says about where it was measured, so that a comparison can
// warn about two that do not compare. No name of the machine or of its user is
// in it.

#include <Canonique/Catch3/Benchmark/Environment.hpp>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

#include "../Progmasoft/Runner/Process.hpp"
#include "BenchmarkEngine.hpp"
#include "Runner/BenchmarkReport.hpp"

#if defined(__APPLE__)
#    include <sys/sysctl.h>
#endif

namespace Canonique::Catch3::Detail
{
    namespace
    {
        using Progmasoft::Catch3::Runner::JsonValue;

        std::string_view
        SystemName() noexcept
        {
#if defined(_WIN32)
            return "windows";
#elif defined(__APPLE__)
            return "macos";
#elif defined(__linux__)
            return "linux";
#else
            return "other";
#endif
        }

        std::string_view
        ArchitectureName() noexcept
        {
#if defined(__x86_64__) || defined(_M_X64)
            return "x86_64";
#elif defined(__aarch64__) || defined(_M_ARM64)
            return "aarch64";
#elif defined(__i386__) || defined(_M_IX86)
            return "x86";
#elif defined(__arm__) || defined(_M_ARM)
            return "arm";
#else
            return "other";
#endif
        }

        std::string
        CompilerName()
        {
#if defined(__clang__)
#    if defined(__apple_build_version__)
            std::string name = "apple-clang ";
#    else
            std::string name = "clang ";
#    endif
            return name + std::to_string(__clang_major__) + "."
                   + std::to_string(__clang_minor__) + "."
                   + std::to_string(__clang_patchlevel__);
#elif defined(__GNUC__)
            return "gcc " + std::to_string(__GNUC__) + "."
                   + std::to_string(__GNUC_MINOR__) + "."
                   + std::to_string(__GNUC_PATCHLEVEL__);
#elif defined(_MSC_VER)
            return "msvc " + std::to_string(_MSC_FULL_VER);
#else
            return "unknown";
#endif
        }

        std::string
        BuildName()
        {
            const BuildFacts facts = CurrentBuildFacts();
            std::string name;
            if (facts.optimized)
            {
                name = *facts.optimized ? "optimized" : "not optimized";
            }
            else
            {
                name = "optimization unknown";
            }
            if (facts.assertions)
            {
                name += *facts.assertions ? ", assertions" : ", no assertions";
            }
            const auto add = [&name](const std::optional<bool> &fact,
                                     std::string_view what) {
                if (fact.value_or(false))
                {
                    name += ", ";
                    name += what;
                }
            };
            add(facts.addressSanitizer, "address sanitizer");
            add(facts.threadSanitizer, "thread sanitizer");
            add(facts.memorySanitizer, "memory sanitizer");
            add(facts.undefinedBehaviorSanitizer,
                "undefined behavior sanitizer");
            add(facts.coverage, "coverage");
            return name;
        }

        /// The model of the processor, or nothing where it cannot be read.
        std::string
        ProcessorName()
        {
#if defined(_WIN32)
            return Progmasoft::Catch3::Runner::ReadEnvironment(
                "PROCESSOR_IDENTIFIER");
#elif defined(__APPLE__)
            char model[256] = {};
            std::size_t size = sizeof(model) - 1U;
            if (sysctlbyname("machdep.cpu.brand_string",
                             model,
                             &size,
                             nullptr,
                             0)
                != 0)
            {
                return {};
            }
            return model;
#elif defined(__linux__)
            std::ifstream file("/proc/cpuinfo");
            std::string line;
            while (std::getline(file, line))
            {
                if (line.rfind("model name", 0) != 0)
                {
                    continue;
                }
                const auto colon = line.find(':');
                if (colon != std::string::npos && colon + 2U <= line.size())
                {
                    return line.substr(colon + 2U);
                }
            }
            return {};
#else
            return {};
#endif
        }
    } // namespace

    JsonValue
    BenchPlatformJson()
    {
        JsonValue platform = JsonValue::Object();
        platform.Set("system", SystemName());
        platform.Set("architecture", ArchitectureName());
        const std::string processor = ProcessorName();
        // Always empty only where no way to read the name is known.
        // cppcheck-suppress knownConditionTrueFalse
        if (!processor.empty())
        {
            platform.Set("processor", Runner::ValidUtf8(processor));
        }
        platform.Set("threads", std::thread::hardware_concurrency());
        platform.Set("compiler", CompilerName());
        platform.Set("build", BuildName());
        return platform;
    }
} // namespace Canonique::Catch3::Detail
