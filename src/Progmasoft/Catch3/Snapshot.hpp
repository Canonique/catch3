// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace Progmasoft::Catch3 {

    /// Updates are deliberately explicit so normal test runs never rewrite
    /// files.
    enum class SnapshotUpdateMode : unsigned char {
        kNever,
        kCreateMissing,
        kAlways,
    };

    enum class SnapshotStatus : unsigned char {
        kMatched,
        kCreated,
        kUpdated,
        kMismatched,
        kInvalidName,
        kInvalidOptions,
        kIoError,
        kParseError,
    };

    struct SnapshotOptions final {
        std::filesystem::path Directory;
        SnapshotUpdateMode UpdateMode = SnapshotUpdateMode::kNever;
        bool NormalizeLineEndings = true;
    };

    /// Options for structural JSON snapshot comparisons (`<Directory>/<name>.json`).
    struct JsonSnapshotOptions final {
        std::filesystem::path Directory;
        SnapshotUpdateMode UpdateMode = SnapshotUpdateMode::kNever;
        bool IgnoreKeyOrder = true;
        double NumberTolerance = 0.0;
        std::string Extension = ".json";
    };

    /// Options for structural XML snapshot comparisons (`<Directory>/<name>.xml`).
    struct XmlSnapshotOptions final {
        std::filesystem::path Directory;
        SnapshotUpdateMode UpdateMode = SnapshotUpdateMode::kNever;
        bool IgnoreAttributeOrder = true;
        bool IgnoreWhitespace = true;
        bool IgnoreComments = true;
        std::string Extension = ".xml";
    };

    /// Options for binary snapshot comparisons (`<Directory>/<name>.bin`).
    struct BinarySnapshotOptions final {
        std::filesystem::path Directory;
        SnapshotUpdateMode UpdateMode = SnapshotUpdateMode::kNever;
        std::string Extension = ".bin";
    };

    /// Structured comparison result; DifferenceLine/Column are one-based for
    /// text snapshots, DifferencePath names the JSON/XML path for structured
    /// snapshots, and DifferenceOffset is the zero-based byte offset for binary
    /// snapshots.
    struct SnapshotResult final {
        SnapshotStatus Status = SnapshotStatus::kInvalidOptions;
        std::filesystem::path File;
        std::string Expected;
        std::string Actual;
        std::string Message;
        std::size_t DifferenceLine = 0;
        std::size_t DifferenceColumn = 0;
        std::string DifferencePath;
        std::size_t DifferenceOffset = 0;
        std::size_t ExpectedSize = 0;
        std::size_t ActualSize = 0;

        [[nodiscard]] bool Succeeded() const noexcept;
    };

    /// Compare against `<Directory>/<name>.snap`; names cannot contain paths.
    [[nodiscard]] SnapshotResult
    CompareSnapshot( std::string_view name,
                     std::string_view actual,
                     const SnapshotOptions& options );

    /// Compare two JSON documents by structure without touching the filesystem.
    [[nodiscard]] SnapshotResult
    CompareJsonStructure( std::string_view expectedJson,
                          std::string_view actualJson,
                          bool ignoreKeyOrder = true,
                          double numberTolerance = 0.0 );

    /// Compare JSON against `<Directory>/<name><Extension>` by structure.
    [[nodiscard]] SnapshotResult
    CompareJsonSnapshot( std::string_view name,
                         std::string_view actualJson,
                         const JsonSnapshotOptions& options );

    /// Compare two XML documents by structure without touching the filesystem.
    [[nodiscard]] SnapshotResult
    CompareXmlStructure( std::string_view expectedXml,
                         std::string_view actualXml,
                         bool ignoreAttributeOrder = true,
                         bool ignoreWhitespace = true,
                         bool ignoreComments = true );

    /// Compare XML against `<Directory>/<name><Extension>` by structure.
    [[nodiscard]] SnapshotResult
    CompareXmlSnapshot( std::string_view name,
                        std::string_view actualXml,
                        const XmlSnapshotOptions& options );

    /// Compare two binary payloads byte by byte without touching the filesystem.
    [[nodiscard]] SnapshotResult
    CompareBinaryData( const std::vector<std::uint8_t>& expectedBytes,
                       const std::vector<std::uint8_t>& actualBytes );

    /// Compare binary data against `<Directory>/<name><Extension>`.
    [[nodiscard]] SnapshotResult
    CompareBinarySnapshot( std::string_view name,
                           const std::vector<std::uint8_t>& actualBytes,
                           const BinarySnapshotOptions& options );

} // namespace Progmasoft::Catch3
