// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Catch3/Snapshot.hpp>
#include <Progmasoft/Runner/Json.hpp>

#include "PugiXml.inl"
#include "SnapshotIO.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace Progmasoft::Catch3
{
    namespace
    {
        using Runner::JsonMembers;
        using Runner::JsonValue;

        [[nodiscard]] std::string
        BytesToString(const std::vector<std::uint8_t> &bytes)
        {
            std::string raw;
            raw.reserve(bytes.size());
            for (const std::uint8_t byte : bytes)
            {
                raw.push_back(static_cast<char>(byte));
            }
            return raw;
        }

        [[nodiscard]] std::vector<std::uint8_t>
        StringToBytes(std::string_view raw)
        {
            std::vector<std::uint8_t> bytes;
            bytes.reserve(raw.size());
            for (const char ch : raw)
            {
                bytes.push_back(
                    static_cast<std::uint8_t>(static_cast<unsigned char>(ch)));
            }
            return bytes;
        }

        [[nodiscard]] const char *
        JsonKindName(JsonValue::Kind kind) noexcept
        {
            switch (kind)
            {
                case JsonValue::Kind::kNull:
                    return "null";
                case JsonValue::Kind::kBoolean:
                    return "boolean";
                case JsonValue::Kind::kNumber:
                    return "number";
                case JsonValue::Kind::kString:
                    return "string";
                case JsonValue::Kind::kArray:
                    return "array";
                case JsonValue::Kind::kObject:
                    return "object";
            }
            return "unknown";
        }

        [[nodiscard]] bool
        IsSimpleJsonKey(std::string_view key) noexcept
        {
            if (key.empty())
            {
                return false;
            }
            for (const unsigned char ch : key)
            {
                const bool letter
                    = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z');
                const bool digit = (ch >= '0' && ch <= '9');
                if (!letter && !digit && ch != '_' && ch != '-')
                {
                    return false;
                }
            }
            return true;
        }

        [[nodiscard]] std::string
        JoinJsonPath(const std::string &base, std::string_view key)
        {
            if (IsSimpleJsonKey(key))
            {
                return base + "." + std::string(key);
            }
            std::string path = base;
            path.push_back('[');
            Runner::AppendJsonString(path, key);
            path.push_back(']');
            return path;
        }

        [[nodiscard]] JsonValue
        CanonicalizeJson(const JsonValue &value, bool sortKeys)
        {
            if (value.IsArray())
            {
                std::vector<JsonValue> items;
                items.reserve(value.Items().size());
                for (const auto &item : value.Items())
                {
                    items.push_back(CanonicalizeJson(item, sortKeys));
                }
                return JsonValue::Array(std::move(items));
            }
            if (value.IsObject())
            {
                JsonMembers members;
                members.reserve(value.Members().size());
                for (const auto &entry : value.Members())
                {
                    members.emplace_back(
                        entry.first, CanonicalizeJson(entry.second, sortKeys));
                }
                if (sortKeys)
                {
                    std::stable_sort(
                        members.begin(),
                        members.end(),
                        [](const auto &left, const auto &right) {
                            return left.first < right.first;
                        });
                }
                return JsonValue::Object(std::move(members));
            }
            return value;
        }

        [[nodiscard]] bool
        SetJsonMismatch(SnapshotResult &result,
                        const std::string &path,
                        std::string detail)
        {
            result.Status = SnapshotStatus::kMismatched;
            result.DifferencePath = path;
            result.Message = "JSON differs at " + path + ": " + std::move(detail);
            return false;
        }

        [[nodiscard]] bool
        CompareJsonNodes(const JsonValue &expected,
                         const JsonValue &actual,
                         const std::string &path,
                         bool ignoreKeyOrder,
                         double tolerance,
                         SnapshotResult &result);

        [[nodiscard]] bool
        CompareJsonObjectsUnordered(const JsonMembers &expectedMembers,
                                    const JsonMembers &actualMembers,
                                    const std::string &path,
                                    double tolerance,
                                    SnapshotResult &result)
        {
            auto sortCopy = [](const JsonMembers &source) {
                std::vector<const std::pair<std::string, JsonValue> *> sorted;
                sorted.reserve(source.size());
                for (const auto &entry : source)
                {
                    sorted.push_back(&entry);
                }
                std::stable_sort(
                    sorted.begin(),
                    sorted.end(),
                    [](const auto *left, const auto *right) {
                        return left->first < right->first;
                    });
                return sorted;
            };

            const auto expectedSorted = sortCopy(expectedMembers);
            const auto actualSorted = sortCopy(actualMembers);
            std::size_t leftIndex = 0;
            std::size_t rightIndex = 0;
            while (leftIndex < expectedSorted.size()
                   && rightIndex < actualSorted.size())
            {
                const auto &expectedEntry = *expectedSorted[leftIndex];
                const auto &actualEntry = *actualSorted[rightIndex];
                if (expectedEntry.first < actualEntry.first)
                {
                    return SetJsonMismatch(
                        result,
                        JoinJsonPath(path, expectedEntry.first),
                        "missing key '" + expectedEntry.first + "'");
                }
                if (actualEntry.first < expectedEntry.first)
                {
                    return SetJsonMismatch(
                        result,
                        JoinJsonPath(path, actualEntry.first),
                        "unexpected key '" + actualEntry.first + "'");
                }
                if (!CompareJsonNodes(expectedEntry.second,
                                      actualEntry.second,
                                      JoinJsonPath(path, expectedEntry.first),
                                      true,
                                      tolerance,
                                      result))
                {
                    return false;
                }
                ++leftIndex;
                ++rightIndex;
            }
            if (leftIndex < expectedSorted.size())
            {
                const auto &key = expectedSorted[leftIndex]->first;
                return SetJsonMismatch(result,
                                       JoinJsonPath(path, key),
                                       "missing key '" + key + "'");
            }
            if (rightIndex < actualSorted.size())
            {
                const auto &key = actualSorted[rightIndex]->first;
                return SetJsonMismatch(result,
                                       JoinJsonPath(path, key),
                                       "unexpected key '" + key + "'");
            }
            return true;
        }

        [[nodiscard]] bool
        CompareJsonObjectsOrdered(const JsonMembers &expectedMembers,
                                  const JsonMembers &actualMembers,
                                  const std::string &path,
                                  double tolerance,
                                  SnapshotResult &result)
        {
            const std::size_t common
                = std::min(expectedMembers.size(), actualMembers.size());
            for (std::size_t index = 0; index < common; ++index)
            {
                if (expectedMembers[index].first != actualMembers[index].first)
                {
                    return SetJsonMismatch(
                        result,
                        JoinJsonPath(path, expectedMembers[index].first),
                        "key order differs at index " + std::to_string(index)
                            + ": expected '" + expectedMembers[index].first
                            + "', got '" + actualMembers[index].first + "'");
                }
                if (!CompareJsonNodes(
                        expectedMembers[index].second,
                        actualMembers[index].second,
                        JoinJsonPath(path, expectedMembers[index].first),
                        false,
                        tolerance,
                        result))
                {
                    return false;
                }
            }
            if (expectedMembers.size() != actualMembers.size())
            {
                return SetJsonMismatch(
                    result,
                    path,
                    "object size mismatch: expected "
                        + std::to_string(expectedMembers.size()) + ", got "
                        + std::to_string(actualMembers.size()));
            }
            return true;
        }

        [[nodiscard]] bool
        CompareJsonNodes(const JsonValue &expected,
                         const JsonValue &actual,
                         const std::string &path,
                         bool ignoreKeyOrder,
                         double tolerance,
                         SnapshotResult &result)
        {
            if (expected.GetKind() != actual.GetKind())
            {
                return SetJsonMismatch(
                    result,
                    path,
                    std::string("type mismatch: expected ")
                        + JsonKindName(expected.GetKind()) + ", got "
                        + JsonKindName(actual.GetKind()));
            }

            switch (expected.GetKind())
            {
                case JsonValue::Kind::kNull:
                    return true;
                case JsonValue::Kind::kBoolean:
                    if (expected.AsBoolean() != actual.AsBoolean())
                    {
                        return SetJsonMismatch(
                            result,
                            path,
                            std::string("expected ")
                                + (expected.AsBoolean() ? "true" : "false")
                                + ", got "
                                + (actual.AsBoolean() ? "true" : "false"));
                    }
                    return true;
                case JsonValue::Kind::kNumber: {
                    const double diff
                        = std::fabs(expected.AsNumber() - actual.AsNumber());
                    if (std::isnan(diff) || diff > tolerance)
                    {
                        return SetJsonMismatch(
                            result,
                            path,
                            "expected " + expected.ToString() + ", got "
                                + actual.ToString());
                    }
                    return true;
                }
                case JsonValue::Kind::kString:
                    if (expected.AsString() != actual.AsString())
                    {
                        return SetJsonMismatch(
                            result,
                            path,
                            "expected " + expected.ToString() + ", got "
                                + actual.ToString());
                    }
                    return true;
                case JsonValue::Kind::kArray: {
                    const auto &leftItems = expected.Items();
                    const auto &rightItems = actual.Items();
                    const std::size_t common
                        = std::min(leftItems.size(), rightItems.size());
                    for (std::size_t index = 0; index < common; ++index)
                    {
                        if (!CompareJsonNodes(leftItems[index],
                                              rightItems[index],
                                              path + "[" + std::to_string(index)
                                                  + "]",
                                              ignoreKeyOrder,
                                              tolerance,
                                              result))
                        {
                            return false;
                        }
                    }
                    if (leftItems.size() != rightItems.size())
                    {
                        return SetJsonMismatch(
                            result,
                            path,
                            "array length mismatch: expected "
                                + std::to_string(leftItems.size()) + ", got "
                                + std::to_string(rightItems.size()));
                    }
                    return true;
                }
                case JsonValue::Kind::kObject:
                    return ignoreKeyOrder
                               ? CompareJsonObjectsUnordered(expected.Members(),
                                                             actual.Members(),
                                                             path,
                                                             tolerance,
                                                             result)
                               : CompareJsonObjectsOrdered(expected.Members(),
                                                           actual.Members(),
                                                           path,
                                                           tolerance,
                                                           result);
            }
            return true;
        }

        [[nodiscard]] std::string
        TrimXmlText(std::string_view text)
        {
            const auto first = text.find_first_not_of(" \t\r\n");
            if (first == std::string_view::npos)
            {
                return {};
            }
            const auto last = text.find_last_not_of(" \t\r\n");
            return std::string(text.substr(first, last - first + 1));
        }

        [[nodiscard]] bool
        SetXmlMismatch(SnapshotResult &result,
                       const std::string &path,
                       std::string detail)
        {
            result.Status = SnapshotStatus::kMismatched;
            result.DifferencePath = path;
            result.Message = "XML differs at " + path + ": " + std::move(detail);
            return false;
        }

        struct XmlComparisonOptions final
        {
            bool IgnoreAttributeOrder = true;
            bool IgnoreWhitespace = true;
            bool IgnoreComments = true;
        };

        [[nodiscard]] std::vector<pugi::xml_node>
        CollectXmlChildren(pugi::xml_node parent,
                           const XmlComparisonOptions &options)
        {
            std::vector<pugi::xml_node> children;
            for (pugi::xml_node child = parent.first_child(); child;
                 child = child.next_sibling())
            {
                const auto type = child.type();
                if (type == pugi::node_declaration)
                {
                    continue;
                }
                if (type == pugi::node_comment && options.IgnoreComments)
                {
                    continue;
                }
                if ((type == pugi::node_pcdata || type == pugi::node_cdata)
                    && options.IgnoreWhitespace
                    && TrimXmlText(child.value()).empty())
                {
                    continue;
                }
                children.push_back(child);
            }
            return children;
        }

        [[nodiscard]] std::vector<std::pair<std::string, std::string>>
        CollectXmlAttributes(pugi::xml_node node, bool sortAttributes)
        {
            std::vector<std::pair<std::string, std::string>> attributes;
            for (pugi::xml_attribute attr = node.first_attribute(); attr;
                 attr = attr.next_attribute())
            {
                attributes.emplace_back(attr.name(), attr.value());
            }
            if (sortAttributes)
            {
                std::stable_sort(
                    attributes.begin(),
                    attributes.end(),
                    [](const auto &left, const auto &right) {
                        return left.first < right.first;
                    });
            }
            return attributes;
        }

        [[nodiscard]] bool
        CompareXmlAttributes(pugi::xml_node expected,
                             pugi::xml_node actual,
                             const std::string &path,
                             bool ignoreAttributeOrder,
                             SnapshotResult &result)
        {
            const auto left
                = CollectXmlAttributes(expected, ignoreAttributeOrder);
            const auto right
                = CollectXmlAttributes(actual, ignoreAttributeOrder);
            std::size_t leftIndex = 0;
            std::size_t rightIndex = 0;
            while (leftIndex < left.size() && rightIndex < right.size())
            {
                if (left[leftIndex].first != right[rightIndex].first)
                {
                    if (!ignoreAttributeOrder)
                    {
                        return SetXmlMismatch(
                            result,
                            path + "@" + left[leftIndex].first,
                            "attribute order differs: expected @"
                                + left[leftIndex].first + ", got @"
                                + right[rightIndex].first);
                    }
                    if (left[leftIndex].first < right[rightIndex].first)
                    {
                        return SetXmlMismatch(
                            result,
                            path + "@" + left[leftIndex].first,
                            "missing attribute '@" + left[leftIndex].first
                                + "'");
                    }
                    return SetXmlMismatch(
                        result,
                        path + "@" + right[rightIndex].first,
                        "unexpected attribute '@" + right[rightIndex].first
                            + "'");
                }
                if (left[leftIndex].second != right[rightIndex].second)
                {
                    return SetXmlMismatch(
                        result,
                        path + "@" + left[leftIndex].first,
                        "expected \"" + left[leftIndex].second + "\", got \""
                            + right[rightIndex].second + "\"");
                }
                ++leftIndex;
                ++rightIndex;
            }
            if (leftIndex < left.size())
            {
                return SetXmlMismatch(
                    result,
                    path + "@" + left[leftIndex].first,
                    "missing attribute '@" + left[leftIndex].first + "'");
            }
            if (rightIndex < right.size())
            {
                return SetXmlMismatch(
                    result,
                    path + "@" + right[rightIndex].first,
                    "unexpected attribute '@" + right[rightIndex].first + "'");
            }
            return true;
        }

        [[nodiscard]] bool
        CompareXmlChildren(pugi::xml_node expectedParent,
                           pugi::xml_node actualParent,
                           const std::string &parentPath,
                           const XmlComparisonOptions &options,
                           SnapshotResult &result);

        [[nodiscard]] bool
        CompareXmlNode(pugi::xml_node expected,
                       pugi::xml_node actual,
                       const std::string &path,
                       const XmlComparisonOptions &options,
                       SnapshotResult &result)
        {
            if (expected.type() != actual.type())
            {
                return SetXmlMismatch(result, path, "node kind mismatch");
            }
            if (expected.type() == pugi::node_element)
            {
                if (std::string_view(expected.name())
                    != std::string_view(actual.name()))
                {
                    return SetXmlMismatch(
                        result,
                        path,
                        std::string("element name mismatch: expected <")
                            + expected.name() + ">, got <" + actual.name()
                            + ">");
                }
                if (!CompareXmlAttributes(expected,
                                          actual,
                                          path,
                                          options.IgnoreAttributeOrder,
                                          result))
                {
                    return false;
                }
                return CompareXmlChildren(
                    expected, actual, path, options, result);
            }
            const std::string leftValue
                = options.IgnoreWhitespace ? TrimXmlText(expected.value())
                                           : std::string(expected.value());
            const std::string rightValue
                = options.IgnoreWhitespace ? TrimXmlText(actual.value())
                                           : std::string(actual.value());
            if (leftValue != rightValue)
            {
                return SetXmlMismatch(result,
                                      path,
                                      "text mismatch: expected \"" + leftValue
                                          + "\", got \"" + rightValue + "\"");
            }
            return true;
        }

        [[nodiscard]] bool
        CompareXmlChildren(pugi::xml_node expectedParent,
                           pugi::xml_node actualParent,
                           const std::string &parentPath,
                           const XmlComparisonOptions &options,
                           SnapshotResult &result)
        {
            const auto left = CollectXmlChildren(expectedParent, options);
            const auto right = CollectXmlChildren(actualParent, options);
            const std::size_t common = std::min(left.size(), right.size());
            for (std::size_t index = 0; index < common; ++index)
            {
                const std::string childLabel
                    = left[index].type() == pugi::node_element
                          ? std::string(left[index].name()) + "["
                                + std::to_string(index + 1) + "]"
                          : "node()[" + std::to_string(index + 1) + "]";
                std::string childPath = parentPath;
                childPath.push_back('/');
                childPath += childLabel;
                if (!CompareXmlNode(
                        left[index], right[index], childPath, options, result))
                {
                    return false;
                }
            }
            if (left.size() != right.size())
            {
                return SetXmlMismatch(
                    result,
                    parentPath.empty() ? "/" : parentPath,
                    "child count mismatch: expected "
                        + std::to_string(left.size()) + ", got "
                        + std::to_string(right.size()));
            }
            return true;
        }

        [[nodiscard]] unsigned int
        XmlParseFlags(const XmlComparisonOptions &options) noexcept
        {
            unsigned int flags = pugi::parse_default;
            if (!options.IgnoreComments)
            {
                flags |= pugi::parse_comments;
            }
            if (!options.IgnoreWhitespace)
            {
                flags |= pugi::parse_ws_pcdata;
            }
            return flags;
        }

        [[nodiscard]] std::string
        SerializeXml(const pugi::xml_document &document)
        {
            std::ostringstream stream;
            document.save(stream, "  ", pugi::format_default);
            return stream.str();
        }

        [[nodiscard]] std::string
        FormatHexByte(std::uint8_t value)
        {
            std::ostringstream stream;
            stream << "0x" << std::hex << std::setw(2) << std::setfill('0')
                   << static_cast<unsigned int>(value);
            return stream.str();
        }

        [[nodiscard]] std::string
        FormatHexOffset(std::size_t offset)
        {
            std::ostringstream stream;
            stream << "0x" << std::hex << std::setw(4) << std::setfill('0')
                   << offset << " (" << std::dec << offset << ")";
            return stream.str();
        }

        [[nodiscard]] bool
        ValidateNameAndDirectory(std::string_view name,
                                 const std::filesystem::path &directory,
                                 SnapshotUpdateMode mode,
                                 std::string_view extension,
                                 SnapshotResult &result)
        {
            if (!Detail::IsSafeSnapshotName(name))
            {
                result.Status = SnapshotStatus::kInvalidName;
                result.Message
                    = "snapshot name must be a non-empty ASCII filename "
                      "component";
                return false;
            }
            if (directory.empty() || !Detail::IsValidUpdateMode(mode)
                || !Detail::IsSafeSnapshotExtension(extension))
            {
                result.Status = SnapshotStatus::kInvalidOptions;
                result.Message
                    = "snapshot directory, extension or update mode is invalid";
                return false;
            }
            return true;
        }

        [[nodiscard]] SnapshotResult
        HandleMissingSnapshot(const std::filesystem::path &directory,
                              SnapshotUpdateMode mode,
                              std::string_view serializedActual,
                              SnapshotResult result)
        {
            if (mode == SnapshotUpdateMode::kNever)
            {
                result.Status = SnapshotStatus::kMismatched;
                result.Message = "snapshot file does not exist";
                return result;
            }
            std::error_code error;
            std::filesystem::create_directories(directory, error);
            if (error
                || !Detail::WriteSnapshotFileAtomically(
                    result.File, serializedActual, false, error))
            {
                result.Status = SnapshotStatus::kIoError;
                result.Message
                    = "could not create snapshot file: " + error.message();
                return result;
            }
            result.Status = SnapshotStatus::kCreated;
            result.Message = "snapshot created";
            return result;
        }

        [[nodiscard]] SnapshotResult
        HandleUpdatedSnapshot(SnapshotUpdateMode mode,
                              std::string_view serializedActual,
                              SnapshotResult result)
        {
            if (mode != SnapshotUpdateMode::kAlways)
            {
                return result;
            }
            std::error_code error;
            if (!Detail::WriteSnapshotFileAtomically(
                    result.File, serializedActual, true, error))
            {
                result.Status = SnapshotStatus::kIoError;
                result.Message
                    = "could not update snapshot file: " + error.message();
                return result;
            }
            result.Status = SnapshotStatus::kUpdated;
            result.Message = "snapshot updated";
            return result;
        }
    } // namespace

    SnapshotResult
    CompareJsonStructure(std::string_view expectedJson,
                         std::string_view actualJson,
                         bool ignoreKeyOrder,
                         double numberTolerance)
    {
        SnapshotResult result;
        if (std::isnan(numberTolerance) || std::isinf(numberTolerance)
            || numberTolerance < 0.0)
        {
            result.Status = SnapshotStatus::kInvalidOptions;
            result.Message
                = "JSON number tolerance must be finite and non-negative";
            return result;
        }

        auto expected = Runner::ParseJson(expectedJson);
        if (!expected)
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message
                = "expected JSON is invalid: " + expected.GetError().Message();
            return result;
        }
        auto actual = Runner::ParseJson(actualJson);
        if (!actual)
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message
                = "actual JSON is invalid: " + actual.GetError().Message();
            return result;
        }

        const auto canonicalExpected
            = CanonicalizeJson(*expected, ignoreKeyOrder);
        const auto canonicalActual = CanonicalizeJson(*actual, ignoreKeyOrder);
        result.Expected = canonicalExpected.ToPrettyString() + "\n";
        result.Actual = canonicalActual.ToPrettyString() + "\n";

        if (CompareJsonNodes(*expected,
                             *actual,
                             "$",
                             ignoreKeyOrder,
                             numberTolerance,
                             result))
        {
            result.Status = SnapshotStatus::kMatched;
            result.Message = "JSON snapshot matched";
        }
        return result;
    }

    SnapshotResult
    CompareJsonSnapshot(std::string_view name,
                        std::string_view actualJson,
                        const JsonSnapshotOptions &options)
    {
        SnapshotResult result;
        if (!ValidateNameAndDirectory(name,
                                      options.Directory,
                                      options.UpdateMode,
                                      options.Extension,
                                      result))
        {
            return result;
        }
        if (std::isnan(options.NumberTolerance)
            || std::isinf(options.NumberTolerance)
            || options.NumberTolerance < 0.0)
        {
            result.Status = SnapshotStatus::kInvalidOptions;
            result.Message
                = "JSON number tolerance must be finite and non-negative";
            return result;
        }

        auto parsedActual = Runner::ParseJson(actualJson);
        if (!parsedActual)
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message
                = "actual JSON is invalid: " + parsedActual.GetError().Message();
            return result;
        }

        result.File
            = options.Directory / (std::string(name) + options.Extension);
        const auto serializedActual
            = CanonicalizeJson(*parsedActual, options.IgnoreKeyOrder)
                  .ToPrettyString()
              + "\n";
        result.Actual = serializedActual;

        bool exists = false;
        std::string fileContents;
        if (!Detail::InspectAndReadSnapshotFile(
                result.File, exists, fileContents, result))
        {
            return result;
        }
        if (!exists)
        {
            return HandleMissingSnapshot(options.Directory,
                                         options.UpdateMode,
                                         serializedActual,
                                         std::move(result));
        }

        auto compared = CompareJsonStructure(fileContents,
                                             actualJson,
                                             options.IgnoreKeyOrder,
                                             options.NumberTolerance);
        compared.File = result.File;
        if (compared.Status == SnapshotStatus::kMatched
            || compared.Status == SnapshotStatus::kParseError)
        {
            return compared;
        }
        return HandleUpdatedSnapshot(
            options.UpdateMode, serializedActual, std::move(compared));
    }

    SnapshotResult
    CompareXmlStructure(std::string_view expectedXml,
                        std::string_view actualXml,
                        bool ignoreAttributeOrder,
                        bool ignoreWhitespace,
                        bool ignoreComments)
    {
        SnapshotResult result;
        const XmlComparisonOptions options{ ignoreAttributeOrder,
                                            ignoreWhitespace,
                                            ignoreComments };
        const unsigned int flags = XmlParseFlags(options);

        pugi::xml_document expectedDoc;
        const auto expectedParsed
            = expectedDoc.load_buffer(expectedXml.data(), expectedXml.size(), flags);
        if (!expectedParsed)
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message = std::string("expected XML is invalid: ")
                             + expectedParsed.description();
            return result;
        }

        pugi::xml_document actualDoc;
        const auto actualParsed
            = actualDoc.load_buffer(actualXml.data(), actualXml.size(), flags);
        if (!actualParsed)
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message = std::string("actual XML is invalid: ")
                             + actualParsed.description();
            return result;
        }

        result.Expected = SerializeXml(expectedDoc);
        result.Actual = SerializeXml(actualDoc);

        if (CompareXmlChildren(expectedDoc, actualDoc, "", options, result))
        {
            result.Status = SnapshotStatus::kMatched;
            result.Message = "XML snapshot matched";
        }
        return result;
    }

    SnapshotResult
    CompareXmlSnapshot(std::string_view name,
                       std::string_view actualXml,
                       const XmlSnapshotOptions &options)
    {
        SnapshotResult result;
        if (!ValidateNameAndDirectory(name,
                                      options.Directory,
                                      options.UpdateMode,
                                      options.Extension,
                                      result))
        {
            return result;
        }

        const XmlComparisonOptions xmlOptions{ options.IgnoreAttributeOrder,
                                               options.IgnoreWhitespace,
                                               options.IgnoreComments };
        pugi::xml_document parsedActual;
        const auto parseResult = parsedActual.load_buffer(
            actualXml.data(), actualXml.size(), XmlParseFlags(xmlOptions));
        if (!parseResult)
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message = std::string("actual XML is invalid: ")
                             + parseResult.description();
            return result;
        }

        result.File
            = options.Directory / (std::string(name) + options.Extension);
        const auto serializedActual = SerializeXml(parsedActual);
        result.Actual = serializedActual;

        bool exists = false;
        std::string fileContents;
        if (!Detail::InspectAndReadSnapshotFile(
                result.File, exists, fileContents, result))
        {
            return result;
        }
        if (!exists)
        {
            return HandleMissingSnapshot(options.Directory,
                                         options.UpdateMode,
                                         serializedActual,
                                         std::move(result));
        }

        auto compared = CompareXmlStructure(fileContents,
                                            actualXml,
                                            options.IgnoreAttributeOrder,
                                            options.IgnoreWhitespace,
                                            options.IgnoreComments);
        compared.File = result.File;
        if (compared.Status == SnapshotStatus::kMatched
            || compared.Status == SnapshotStatus::kParseError)
        {
            return compared;
        }
        return HandleUpdatedSnapshot(
            options.UpdateMode, serializedActual, std::move(compared));
    }

    SnapshotResult
    CompareBinaryData(const std::vector<std::uint8_t> &expectedBytes,
                      const std::vector<std::uint8_t> &actualBytes)
    {
        SnapshotResult result;
        result.Expected = BytesToString(expectedBytes);
        result.Actual = BytesToString(actualBytes);
        result.ExpectedSize = expectedBytes.size();
        result.ActualSize = actualBytes.size();

        const std::size_t common
            = std::min(expectedBytes.size(), actualBytes.size());
        for (std::size_t offset = 0; offset < common; ++offset)
        {
            if (expectedBytes[offset] != actualBytes[offset])
            {
                result.Status = SnapshotStatus::kMismatched;
                result.DifferenceOffset = offset;
                result.Message = "binary differs at offset "
                                 + FormatHexOffset(offset) + ": expected "
                                 + FormatHexByte(expectedBytes[offset])
                                 + ", got "
                                 + FormatHexByte(actualBytes[offset])
                                 + " (sizes: expected "
                                 + std::to_string(expectedBytes.size())
                                 + " bytes, got "
                                 + std::to_string(actualBytes.size())
                                 + " bytes)";
                return result;
            }
        }
        if (expectedBytes.size() != actualBytes.size())
        {
            result.Status = SnapshotStatus::kMismatched;
            result.DifferenceOffset = common;
            result.Message = "binary length differs at offset "
                             + FormatHexOffset(common) + ": expected "
                             + std::to_string(expectedBytes.size())
                             + " bytes, got "
                             + std::to_string(actualBytes.size()) + " bytes";
            return result;
        }

        result.Status = SnapshotStatus::kMatched;
        result.Message = "binary snapshot matched";
        return result;
    }

    SnapshotResult
    CompareBinarySnapshot(std::string_view name,
                          const std::vector<std::uint8_t> &actualBytes,
                          const BinarySnapshotOptions &options)
    {
        SnapshotResult result;
        if (!ValidateNameAndDirectory(name,
                                      options.Directory,
                                      options.UpdateMode,
                                      options.Extension,
                                      result))
        {
            return result;
        }

        result.File
            = options.Directory / (std::string(name) + options.Extension);
        const auto rawActual = BytesToString(actualBytes);
        result.Actual = rawActual;
        result.ActualSize = actualBytes.size();

        bool exists = false;
        std::string fileContents;
        if (!Detail::InspectAndReadSnapshotFile(
                result.File, exists, fileContents, result))
        {
            return result;
        }
        if (!exists)
        {
            return HandleMissingSnapshot(options.Directory,
                                         options.UpdateMode,
                                         rawActual,
                                         std::move(result));
        }

        auto compared
            = CompareBinaryData(StringToBytes(fileContents), actualBytes);
        compared.File = result.File;
        if (compared.Status == SnapshotStatus::kMatched)
        {
            return compared;
        }
        return HandleUpdatedSnapshot(
            options.UpdateMode, rawActual, std::move(compared));
    }
} // namespace Progmasoft::Catch3
