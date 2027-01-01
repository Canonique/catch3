// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

// The catch3-bench document around the entries of the benchmarks.

#include <Progmasoft/Catch3/Version.hpp>
#include <cstddef>
#include <utility>

#include "BenchmarkReport.hpp"

namespace Canonique::Catch3::Runner
{
    namespace
    {
        using Progmasoft::Catch3::Runner::JsonValue;

        /// The bytes of the well-formed UTF-8 character at `at`, or 0.
        std::size_t
        CharacterLength(std::string_view text, std::size_t at) noexcept
        {
            const auto lead = static_cast<unsigned char>(text[at]);
            if (lead < 0x80U)
            {
                return 1;
            }
            std::size_t length = 0;
            // The range of the second byte leaves out overlong forms,
            // surrogates and what lies beyond U+10FFFF.
            unsigned low = 0x80U;
            unsigned high = 0xBFU;
            if (lead >= 0xC2U && lead <= 0xDFU)
            {
                length = 2;
            }
            else if (lead >= 0xE0U && lead <= 0xEFU)
            {
                length = 3;
                low = lead == 0xE0U ? 0xA0U : 0x80U;
                high = lead == 0xEDU ? 0x9FU : 0xBFU;
            }
            else if (lead >= 0xF0U && lead <= 0xF4U)
            {
                length = 4;
                low = lead == 0xF0U ? 0x90U : 0x80U;
                high = lead == 0xF4U ? 0x8FU : 0xBFU;
            }
            if (length == 0 || text.size() - at < length)
            {
                return 0;
            }
            for (std::size_t index = 1; index < length; ++index)
            {
                const auto next = static_cast<unsigned char>(text[at + index]);
                if (next < (index == 1 ? low : 0x80U)
                    || next > (index == 1 ? high : 0xBFU))
                {
                    return 0;
                }
            }
            return length;
        }

    } // namespace

    std::string
    Visible(std::string_view text)
    {
        constexpr std::string_view digits = "0123456789abcdef";
        std::string visible;
        for (const char character : text)
        {
            const auto code = static_cast<unsigned char>(character);
            if (character == '\n')
            {
                visible += "\\n";
            }
            else if (character == '\r')
            {
                visible += "\\r";
            }
            else if (character == '\t')
            {
                visible += "\\t";
            }
            else if (code < 0x20U || code == 0x7FU)
            {
                visible += "\\x";
                visible += digits[code >> 4U];
                visible += digits[code & 0xFU];
            }
            else
            {
                visible += character;
            }
        }
        return visible;
    }

    std::string
    ValidUtf8(std::string_view text)
    {
        std::string valid;
        valid.reserve(text.size());
        for (std::size_t at = 0; at < text.size();)
        {
            const std::size_t length = CharacterLength(text, at);
            if (length == 0)
            {
                valid += "\xEF\xBF\xBD";
                ++at;
                continue;
            }
            valid.append(text.substr(at, length));
            at += length;
        }
        return valid;
    }

    JsonValue
    BenchDocument(std::string_view binary, std::vector<JsonValue> entries)
    {
        JsonValue document = JsonValue::Object();
        document.Set("format", "catch3-bench");
        document.Set("version", kBenchReportVersion);
        document.Set("catch3", Progmasoft::Catch3::kVersion);
        document.Set("binary", ValidUtf8(binary));
        document.Set("benchmarks", JsonValue::Array(std::move(entries)));
        return document;
    }
} // namespace Canonique::Catch3::Runner
