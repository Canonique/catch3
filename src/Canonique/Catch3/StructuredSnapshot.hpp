// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Message.hpp>
#include <Progmasoft/Catch3/Snapshot.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Canonique::Catch3
{
    using ::Progmasoft::Catch3::SnapshotResult;
    using ::Progmasoft::Catch3::SnapshotStatus;
    using ::Progmasoft::Catch3::SnapshotUpdateMode;

    /// Options for JSON snapshots, stored as `<Directory>/<name>.json`.
    struct JsonSnapshotOptions final
    {
        std::filesystem::path Directory;
        SnapshotUpdateMode UpdateMode = SnapshotUpdateMode::kNever;
        bool IgnoreKeyOrder = true;
        /// The largest accepted absolute difference of two numbers. Zero
        /// compares the decimal values exactly.
        double NumberTolerance = 0.0;
        std::string Extension = ".json";
    };

    /// Options for XML snapshots, stored as `<Directory>/<name>.xml`.
    struct XmlSnapshotOptions final
    {
        std::filesystem::path Directory;
        SnapshotUpdateMode UpdateMode = SnapshotUpdateMode::kNever;
        bool IgnoreAttributeOrder = true;
        bool IgnoreWhitespace = true;
        bool IgnoreComments = true;
        std::string Extension = ".xml";
    };

    /// Options for binary snapshots, stored as `<Directory>/<name>.bin`.
    struct BinarySnapshotOptions final
    {
        std::filesystem::path Directory;
        SnapshotUpdateMode UpdateMode = SnapshotUpdateMode::kNever;
        std::string Extension = ".bin";
    };

    /// Compares two JSON documents by structure. On a mismatch
    /// `DifferencePath` names the first differing value.
    [[nodiscard]] SnapshotResult
    CompareJsonStructure(std::string_view expectedJson,
                         std::string_view actualJson,
                         bool ignoreKeyOrder = true,
                         double numberTolerance = 0.0);

    /// Compares JSON with the snapshot `<Directory>/<name><Extension>`.
    [[nodiscard]] SnapshotResult
    CompareJsonSnapshot(std::string_view name,
                        std::string_view actualJson,
                        const JsonSnapshotOptions &options);

    /// Compares two XML documents by structure. On a mismatch
    /// `DifferencePath` names the first differing node or attribute.
    [[nodiscard]] SnapshotResult
    CompareXmlStructure(std::string_view expectedXml,
                        std::string_view actualXml,
                        bool ignoreAttributeOrder = true,
                        bool ignoreWhitespace = true,
                        bool ignoreComments = true);

    /// Compares XML with the snapshot `<Directory>/<name><Extension>`.
    [[nodiscard]] SnapshotResult
    CompareXmlSnapshot(std::string_view name,
                       std::string_view actualXml,
                       const XmlSnapshotOptions &options);

    /// Compares two binary payloads. On a mismatch `DifferenceOffset` is the
    /// zero-based offset of the first differing byte.
    [[nodiscard]] SnapshotResult
    CompareBinaryData(const std::vector<std::uint8_t> &expectedBytes,
                      const std::vector<std::uint8_t> &actualBytes);

    /// Compares bytes with the snapshot `<Directory>/<name><Extension>`.
    [[nodiscard]] SnapshotResult
    CompareBinarySnapshot(std::string_view name,
                          const std::vector<std::uint8_t> &actualBytes,
                          const BinarySnapshotOptions &options);
} // namespace Canonique::Catch3

// CATCH_CONFIG_PREFIX_ALL brings CATCH_CONFIG_PREFIX_MESSAGES with it.
#if defined(CATCH_CONFIG_PREFIX_MESSAGES)
#    define CATCH3_INTERNAL_INFO(...) CATCH_INFO(__VA_ARGS__)
#else
#    define CATCH3_INTERNAL_INFO(...) INFO(__VA_ARGS__)
#endif
#if defined(CATCH_CONFIG_PREFIX_ALL)
#    define CATCH3_INTERNAL_CHECK(...) CATCH_CHECK(__VA_ARGS__)
#    define CATCH3_INTERNAL_REQUIRE(...) CATCH_REQUIRE(__VA_ARGS__)
#else
#    define CATCH3_INTERNAL_CHECK(...) CHECK(__VA_ARGS__)
#    define CATCH3_INTERNAL_REQUIRE(...) REQUIRE(__VA_ARGS__)
#endif

/// Evaluates `call` once, adds `message` of its result to the report and
/// asserts that the result succeeded.
#define CATCH3_INTERNAL_VERIFY(ASSERTION, message, ...)                        \
    do                                                                         \
    {                                                                          \
        const auto catch3Verification = __VA_ARGS__;                           \
        CATCH3_INTERNAL_INFO(catch3Verification.message);                      \
        ASSERTION(catch3Verification.Succeeded());                             \
    } while (false)

/// As CATCH3_CHECK_SNAPSHOT, but ends the test case on failure.
#define CATCH3_REQUIRE_SNAPSHOT(name, actual, options)                         \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_REQUIRE,                                               \
        Message,                                                               \
        ::Progmasoft::Catch3::CompareSnapshot(name, actual, options))

/// Compares a JSON payload with a named snapshot by structure.
#define CATCH3_CHECK_JSON_SNAPSHOT(name, actual, options)                      \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_CHECK,                                                 \
        Message,                                                               \
        ::Canonique::Catch3::CompareJsonSnapshot(name, actual, options))

/// As CATCH3_CHECK_JSON_SNAPSHOT, but ends the test case on failure.
#define CATCH3_REQUIRE_JSON_SNAPSHOT(name, actual, options)                    \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_REQUIRE,                                               \
        Message,                                                               \
        ::Canonique::Catch3::CompareJsonSnapshot(name, actual, options))

/// Compares an XML payload with a named snapshot by structure.
#define CATCH3_CHECK_XML_SNAPSHOT(name, actual, options)                       \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_CHECK,                                                 \
        Message,                                                               \
        ::Canonique::Catch3::CompareXmlSnapshot(name, actual, options))

/// As CATCH3_CHECK_XML_SNAPSHOT, but ends the test case on failure.
#define CATCH3_REQUIRE_XML_SNAPSHOT(name, actual, options)                     \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_REQUIRE,                                               \
        Message,                                                               \
        ::Canonique::Catch3::CompareXmlSnapshot(name, actual, options))

/// Compares binary data with a named snapshot byte by byte.
#define CATCH3_CHECK_BINARY_SNAPSHOT(name, actual, options)                    \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_CHECK,                                                 \
        Message,                                                               \
        ::Canonique::Catch3::CompareBinarySnapshot(name, actual, options))

/// As CATCH3_CHECK_BINARY_SNAPSHOT, but ends the test case on failure.
#define CATCH3_REQUIRE_BINARY_SNAPSHOT(name, actual, options)                  \
    CATCH3_INTERNAL_VERIFY(                                                    \
        CATCH3_INTERNAL_REQUIRE,                                               \
        Message,                                                               \
        ::Canonique::Catch3::CompareBinarySnapshot(name, actual, options))
