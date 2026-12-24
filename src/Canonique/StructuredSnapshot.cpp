// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/StructuredSnapshot.hpp>
#include <Progmasoft/Runner/Json.hpp>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iomanip>
#include <map>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "../Progmasoft/PugiXml.inl"
#include "SnapshotIO.hpp"

namespace Canonique::Catch3
{
    namespace
    {
        using ::Progmasoft::Catch3::Runner::AppendJsonString;
        using ::Progmasoft::Catch3::Runner::JsonMembers;
        using ::Progmasoft::Catch3::Runner::JsonNumbers;
        using ::Progmasoft::Catch3::Runner::JsonValue;
        using ::Progmasoft::Catch3::Runner::ParseJson;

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
            AppendJsonString(path, key);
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
                        entry.first,
                        CanonicalizeJson(entry.second, sortKeys));
                }
                if (sortKeys)
                {
                    std::stable_sort(members.begin(),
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
            result.Message
                = "JSON differs at " + path + ": " + std::move(detail);
            return false;
        }

        /// A JSON number as sign, significant digits and decimal exponent:
        /// its value is 0.<Digits> times ten to the Exponent.
        struct Decimal final
        {
            bool Negative = false;
            std::string Digits;
            std::int64_t Exponent = 0;
            /// False for an exponent too large to hold.
            bool Exact = true;
        };

        [[nodiscard]] Decimal
        ParseDecimal(std::string_view text)
        {
            Decimal number;
            std::size_t index = 0;
            if (index < text.size() && text[index] == '-')
            {
                number.Negative = true;
                ++index;
            }
            const auto isDigit = [&] {
                return index < text.size() && text[index] >= '0'
                       && text[index] <= '9';
            };
            for (; isDigit(); ++index)
            {
                number.Digits.push_back(text[index]);
                ++number.Exponent;
            }
            if (index < text.size() && text[index] == '.')
            {
                for (++index; isDigit(); ++index)
                {
                    number.Digits.push_back(text[index]);
                }
            }
            if (index < text.size()
                && (text[index] == 'e' || text[index] == 'E'))
            {
                ++index;
                const bool down = index < text.size() && text[index] == '-';
                if (down || (index < text.size() && text[index] == '+'))
                {
                    ++index;
                }
                constexpr std::int64_t kLargest = 1'000'000'000'000'000;
                std::int64_t power = 0;
                for (; isDigit(); ++index)
                {
                    power = power * 10 + (text[index] - '0');
                    if (power > kLargest)
                    {
                        power = kLargest;
                        number.Exact = false;
                    }
                }
                number.Exponent += down ? -power : power;
            }
            const auto first = number.Digits.find_first_not_of('0');
            if (first == std::string::npos)
            {
                return {};
            }
            number.Exponent -= static_cast<std::int64_t>(first);
            number.Digits.erase(number.Digits.find_last_not_of('0') + 1);
            number.Digits.erase(0, first);
            return number;
        }

        [[nodiscard]] bool
        SameDecimal(const std::string &left, const std::string &right)
        {
            const Decimal a = ParseDecimal(left);
            const Decimal b = ParseDecimal(right);
            if (!a.Exact || !b.Exact)
            {
                return left == right;
            }
            return a.Negative == b.Negative && a.Exponent == b.Exponent
                   && a.Digits == b.Digits;
        }

        /// The magnitude of an integer literal that fits in 64 bits.
        [[nodiscard]] bool
        ParseMagnitude(std::string_view text, std::uint64_t &magnitude) noexcept
        {
            if (!text.empty() && text.front() == '-')
            {
                text.remove_prefix(1);
            }
            magnitude = 0;
            for (const char ch : text)
            {
                if (ch < '0' || ch > '9')
                {
                    return false;
                }
                const auto digit = static_cast<std::uint64_t>(ch - '0');
                if (magnitude > (UINT64_MAX - digit) / 10)
                {
                    return false;
                }
                magnitude = magnitude * 10 + digit;
            }
            return !text.empty();
        }

        /// Equal decimal values always match. With a tolerance, the difference
        /// of two 64-bit integers is exact and other numbers are compared as
        /// doubles.
        [[nodiscard]] bool
        NumbersMatch(const JsonValue &expected,
                     const JsonValue &actual,
                     double tolerance)
        {
            const std::string &left = expected.NumberText();
            const std::string &right = actual.NumberText();
            if (SameDecimal(left, right))
            {
                return true;
            }
            if (!(tolerance > 0.0))
            {
                return false;
            }
            std::uint64_t a = 0;
            std::uint64_t b = 0;
            if (ParseMagnitude(left, a) && ParseMagnitude(right, b))
            {
                const bool sameSign
                    = (left.front() == '-') == (right.front() == '-');
                if (sameSign || a <= UINT64_MAX - b)
                {
                    std::uint64_t distance = a + b;
                    if (sameSign)
                    {
                        distance = a > b ? a - b : b - a;
                    }
                    constexpr double kTwoToThe64 = 18446744073709551616.0;
                    return tolerance >= kTwoToThe64
                           || distance <= static_cast<std::uint64_t>(tolerance);
                }
            }
            return std::fabs(expected.AsNumber() - actual.AsNumber())
                   <= tolerance;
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
                std::stable_sort(sorted.begin(),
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
                return SetJsonMismatch(result,
                                       path,
                                       std::string("type mismatch: expected ")
                                           + JsonKindName(expected.GetKind())
                                           + ", got "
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
                case JsonValue::Kind::kNumber:
                    if (!NumbersMatch(expected, actual, tolerance))
                    {
                        return SetJsonMismatch(result,
                                               path,
                                               "expected " + expected.ToString()
                                                   + ", got "
                                                   + actual.ToString());
                    }
                    return true;
                case JsonValue::Kind::kString:
                    if (expected.AsString() != actual.AsString())
                    {
                        return SetJsonMismatch(result,
                                               path,
                                               "expected " + expected.ToString()
                                                   + ", got "
                                                   + actual.ToString());
                    }
                    return true;
                case JsonValue::Kind::kArray:
                {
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
            result.Message
                = "XML differs at " + path + ": " + std::move(detail);
            return false;
        }

        struct XmlComparisonOptions final
        {
            bool IgnoreAttributeOrder = true;
            bool IgnoreWhitespace = true;
            bool IgnoreComments = true;
        };

        /// One child as the comparison sees it: adjacent text and CDATA
        /// sections, also around an ignored comment, are one text child.
        struct XmlChild final
        {
            pugi::xml_node Node;
            std::string Text;
            /// Text without its white space between CDATA sections.
            std::string Solid;
            bool IsText = false;
            bool HasCData = false;
        };

        /// With IgnoreWhitespace, the white space of an element follows its
        /// content: beside other markup it is layout when there is no other
        /// text, and part of the text in mixed content, which is compared as
        /// it is. The text of an element without other markup is trimmed,
        /// unless it has a CDATA section. xml:space="preserve" keeps
        /// everything.
        [[nodiscard]] std::vector<XmlChild>
        CollectXmlChildren(pugi::xml_node parent,
                           const XmlComparisonOptions &options,
                           bool preserveSpace)
        {
            std::vector<XmlChild> children;
            for (pugi::xml_node child = parent.first_child(); child;
                 child = child.next_sibling())
            {
                const auto type = child.type();
                if (type == pugi::node_declaration || type == pugi::node_doctype
                    || (type == pugi::node_comment && options.IgnoreComments))
                {
                    continue;
                }
                const bool isText
                    = type == pugi::node_pcdata || type == pugi::node_cdata;
                if (!isText)
                {
                    children.push_back(
                        XmlChild{ child, child.value(), {}, false, false });
                    continue;
                }
                if (children.empty() || !children.back().IsText)
                {
                    children.push_back(XmlChild{ child, {}, {}, true, false });
                }
                children.back().Text += child.value();
                if (type == pugi::node_cdata
                    || !TrimXmlText(child.value()).empty())
                {
                    children.back().Solid += child.value();
                }
                children.back().HasCData
                    = children.back().HasCData || type == pugi::node_cdata;
            }

            const bool atDocument = parent.type() == pugi::node_document;
            if (!atDocument && (!options.IgnoreWhitespace || preserveSpace))
            {
                return children;
            }
            for (auto &child : children)
            {
                if (child.HasCData && options.IgnoreWhitespace
                    && !preserveSpace)
                {
                    child.Text = child.Solid;
                }
            }
            const auto isLayout = [](const XmlChild &child) {
                return child.IsText && !child.HasCData
                       && TrimXmlText(child.Text).empty();
            };
            const bool hasMarkup = std::any_of(children.begin(),
                                               children.end(),
                                               [](const XmlChild &child) {
                                                   return !child.IsText;
                                               });
            const bool hasText
                = std::any_of(children.begin(),
                              children.end(),
                              [&](const XmlChild &child) {
                                  return child.IsText && !isLayout(child);
                              });
            if (atDocument || (hasMarkup && !hasText))
            {
                children.erase(
                    std::remove_if(children.begin(), children.end(), isLayout),
                    children.end());
            }
            else if (!hasMarkup)
            {
                for (auto &child : children)
                {
                    if (!child.HasCData)
                    {
                        child.Text = TrimXmlText(child.Text);
                    }
                }
                children.erase(
                    std::remove_if(children.begin(), children.end(), isLayout),
                    children.end());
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
                std::stable_sort(attributes.begin(),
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
                    return SetXmlMismatch(result,
                                          path + "@" + right[rightIndex].first,
                                          "unexpected attribute '@"
                                              + right[rightIndex].first + "'");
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
                return SetXmlMismatch(result,
                                      path + "@" + left[leftIndex].first,
                                      "missing attribute '@"
                                          + left[leftIndex].first + "'");
            }
            if (rightIndex < right.size())
            {
                return SetXmlMismatch(result,
                                      path + "@" + right[rightIndex].first,
                                      "unexpected attribute '@"
                                          + right[rightIndex].first + "'");
            }
            return true;
        }

        /// The name a child has in messages.
        [[nodiscard]] std::string
        XmlKind(const XmlChild &child)
        {
            if (child.IsText)
            {
                return "text()";
            }
            switch (child.Node.type())
            {
                case pugi::node_element:
                    return child.Node.name();
                case pugi::node_comment:
                    return "comment()";
                default:
                    return "processing-instruction()";
            }
        }

        [[nodiscard]] std::string
        DescribeXmlChild(const XmlChild &child)
        {
            if (child.IsText)
            {
                return "text \"" + child.Text + "\"";
            }
            switch (child.Node.type())
            {
                case pugi::node_element:
                    return std::string("<") + child.Node.name() + ">";
                case pugi::node_comment:
                    return "comment \"" + child.Text + "\"";
                default:
                    return std::string("<?") + child.Node.name() + "?>";
            }
        }

        /// The path of `children[index]`, numbered among the siblings of the
        /// same name, from one.
        [[nodiscard]] std::string
        XmlChildPath(const std::string &parentPath,
                     const std::vector<XmlChild> &children,
                     std::size_t index)
        {
            const std::string kind = XmlKind(children[index]);
            std::size_t position = 1;
            for (std::size_t before = 0; before < index; ++before)
            {
                if (XmlKind(children[before]) == kind)
                {
                    ++position;
                }
            }
            return parentPath + "/" + kind + "[" + std::to_string(position)
                   + "]";
        }

        /// The positions of XmlChildPath for all children at once: counting
        /// for each child would be quadratic for a long list.
        [[nodiscard]] std::vector<std::size_t>
        XmlChildPositions(const std::vector<XmlChild> &children)
        {
            std::map<std::string, std::size_t> seen;
            std::vector<std::size_t> positions;
            positions.reserve(children.size());
            for (const auto &child : children)
            {
                positions.push_back(++seen[XmlKind(child)]);
            }
            return positions;
        }

        [[nodiscard]] bool
        CompareXmlChildren(pugi::xml_node expectedParent,
                           pugi::xml_node actualParent,
                           const std::string &parentPath,
                           const XmlComparisonOptions &options,
                           bool preserveSpace,
                           SnapshotResult &result)
        {
            const auto left
                = CollectXmlChildren(expectedParent, options, preserveSpace);
            const auto right
                = CollectXmlChildren(actualParent, options, preserveSpace);
            const auto positions = XmlChildPositions(left);
            const std::size_t common = std::min(left.size(), right.size());
            for (std::size_t index = 0; index < common; ++index)
            {
                const XmlChild &expected = left[index];
                const XmlChild &actual = right[index];
                const auto path = [&] {
                    return parentPath + "/" + XmlKind(expected) + "["
                           + std::to_string(positions[index]) + "]";
                };
                const bool element
                    = !expected.IsText
                      && expected.Node.type() == pugi::node_element;
                if (expected.IsText != actual.IsText
                    || (!expected.IsText
                        && expected.Node.type() != actual.Node.type()))
                {
                    return SetXmlMismatch(
                        result,
                        path(),
                        "expected " + DescribeXmlChild(expected) + ", got "
                            + DescribeXmlChild(actual));
                }
                if (element)
                {
                    if (std::string_view(expected.Node.name())
                        != actual.Node.name())
                    {
                        return SetXmlMismatch(result,
                                              path(),
                                              "element name mismatch: expected "
                                                  + DescribeXmlChild(expected)
                                                  + ", got "
                                                  + DescribeXmlChild(actual));
                    }
                    const std::string childPath = path();
                    const std::string_view space
                        = expected.Node.attribute("xml:space").value();
                    const bool preserve
                        = space == "preserve"
                          || (preserveSpace && space != "default");
                    if (!CompareXmlAttributes(expected.Node,
                                              actual.Node,
                                              childPath,
                                              options.IgnoreAttributeOrder,
                                              result)
                        || !CompareXmlChildren(expected.Node,
                                               actual.Node,
                                               childPath,
                                               options,
                                               preserve,
                                               result))
                    {
                        return false;
                    }
                    continue;
                }
                if (!expected.IsText
                    && std::string_view(expected.Node.name())
                           != actual.Node.name())
                {
                    return SetXmlMismatch(
                        result,
                        path(),
                        "processing instruction target mismatch: expected "
                            + DescribeXmlChild(expected) + ", got "
                            + DescribeXmlChild(actual));
                }
                const bool trim = !expected.IsText && options.IgnoreWhitespace;
                const std::string leftValue
                    = trim ? TrimXmlText(expected.Text) : expected.Text;
                const std::string rightValue
                    = trim ? TrimXmlText(actual.Text) : actual.Text;
                if (leftValue != rightValue)
                {
                    std::string message = "text mismatch: expected \"";
                    message += leftValue;
                    message += "\", got \"";
                    message += rightValue;
                    message += '"';
                    return SetXmlMismatch(result, path(), message);
                }
            }
            if (left.size() != right.size())
            {
                const bool missing = left.size() > right.size();
                const auto &longer = missing ? left : right;
                return SetXmlMismatch(
                    result,
                    parentPath.empty() ? "/" : parentPath,
                    "child count mismatch: expected "
                        + std::to_string(left.size()) + ", got "
                        + std::to_string(right.size()) + "; "
                        + (missing ? "missing " : "unexpected ")
                        + DescribeXmlChild(longer[common]) + " at "
                        + XmlChildPath(parentPath, longer, common));
            }
            return true;
        }

        /// The documented limit of the JSON reader, doubled: the comparison
        /// recurses once per level.
        constexpr std::size_t kMaximumXmlDepth = 512;

        /// Parses `text` as one well-formed document. pugixml drops text after
        /// the root element and takes several roots, so both are refused here.
        /// Returns what is wrong, or nothing.
        [[nodiscard]] std::string
        LoadXml(pugi::xml_document &document,
                std::string_view text,
                const XmlComparisonOptions &options,
                bool keepWhitespace)
        {
            unsigned int flags
                = pugi::parse_default | pugi::parse_pi | pugi::parse_fragment;
            if (!options.IgnoreComments)
            {
                flags |= pugi::parse_comments;
            }
            if (keepWhitespace)
            {
                flags |= pugi::parse_ws_pcdata;
            }
            const auto parsed
                = document.load_buffer(text.data(), text.size(), flags);
            if (!parsed)
            {
                return std::string(parsed.description()) + " at offset "
                       + std::to_string(parsed.offset);
            }

            std::size_t roots = 0;
            for (pugi::xml_node child = document.first_child(); child;
                 child = child.next_sibling())
            {
                if (child.type() == pugi::node_element)
                {
                    ++roots;
                }
                else if (child.type() == pugi::node_cdata
                         || (child.type() == pugi::node_pcdata
                             && !TrimXmlText(child.value()).empty()))
                {
                    return "text outside the root element";
                }
            }
            if (roots != 1)
            {
                return roots == 0 ? "no root element"
                                  : "more than one root element";
            }

            std::size_t depth = 0;
            pugi::xml_node node = document.document_element();
            while (node)
            {
                if (node.first_child())
                {
                    node = node.first_child();
                    if (++depth > kMaximumXmlDepth)
                    {
                        return "nested deeper than "
                               + std::to_string(kMaximumXmlDepth) + " levels";
                    }
                    continue;
                }
                while (depth > 0 && !node.next_sibling())
                {
                    node = node.parent();
                    --depth;
                }
                node = depth > 0 ? node.next_sibling() : pugi::xml_node{};
            }
            return {};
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

        /// `formatted` when it compares equal to the output it was made from,
        /// and the output itself when formatting would change what is
        /// compared, so that a snapshot just written always matches.
        [[nodiscard]] std::string
        PreferFormatted(std::string formatted,
                        std::string_view actual,
                        const Detail::SnapshotComparer &compare)
        {
            if (compare(formatted).Status == SnapshotStatus::kMatched)
            {
                return formatted;
            }
            return std::string(actual);
        }

        [[nodiscard]] bool
        IsValidTolerance(double tolerance) noexcept
        {
            return std::isfinite(tolerance) && tolerance >= 0.0;
        }

        constexpr const char *kInvalidTolerance
            = "JSON number tolerance must be finite and non-negative";
    } // namespace

    SnapshotResult
    CompareJsonStructure(std::string_view expectedJson,
                         std::string_view actualJson,
                         bool ignoreKeyOrder,
                         double numberTolerance)
    {
        SnapshotResult result;
        if (!IsValidTolerance(numberTolerance))
        {
            result.Status = SnapshotStatus::kInvalidOptions;
            result.Message = kInvalidTolerance;
            return result;
        }

        auto expected = ParseJson(expectedJson, JsonNumbers::kKeepText);
        if (!expected)
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message
                = "expected JSON is invalid: " + expected.GetError().Message();
            return result;
        }
        auto actual = ParseJson(actualJson, JsonNumbers::kKeepText);
        if (!actual)
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message
                = "actual JSON is invalid: " + actual.GetError().Message();
            return result;
        }

        result.Expected
            = CanonicalizeJson(*expected, ignoreKeyOrder).ToPrettyString();
        result.Actual
            = CanonicalizeJson(*actual, ignoreKeyOrder).ToPrettyString();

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
        if (!IsValidTolerance(options.NumberTolerance))
        {
            result.Status = SnapshotStatus::kInvalidOptions;
            result.Message = kInvalidTolerance;
            return result;
        }

        auto parsedActual = ParseJson(actualJson, JsonNumbers::kKeepText);
        if (!parsedActual)
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message = "actual JSON is invalid: "
                             + parsedActual.GetError().Message();
            return result;
        }

        result.File
            = options.Directory / (std::string(name) + options.Extension);
        result.Actual = CanonicalizeJson(*parsedActual, options.IgnoreKeyOrder)
                            .ToPrettyString();

        const Detail::SnapshotComparer compare
            = [&](const std::string &stored) {
                  return CompareJsonStructure(stored,
                                              actualJson,
                                              options.IgnoreKeyOrder,
                                              options.NumberTolerance);
              };
        const std::string formatted = result.Actual;
        return Detail::RunSnapshot(
            options.UpdateMode,
            std::move(result),
            compare,
            [&] {
                return PreferFormatted(formatted, actualJson, compare);
            });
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

        pugi::xml_document expectedDoc;
        if (const auto error = LoadXml(expectedDoc, expectedXml, options, true);
            !error.empty())
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message = "expected XML is invalid: " + error;
            return result;
        }

        pugi::xml_document actualDoc;
        if (const auto error = LoadXml(actualDoc, actualXml, options, true);
            !error.empty())
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message = "actual XML is invalid: " + error;
            return result;
        }

        result.Expected = expectedXml;
        result.Actual = actualXml;

        if (CompareXmlChildren(expectedDoc,
                               actualDoc,
                               "",
                               options,
                               false,
                               result))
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

        // Without the white space of the layout, so that it can be indented.
        pugi::xml_document parsedActual;
        if (const auto error
            = LoadXml(parsedActual,
                      actualXml,
                      XmlComparisonOptions{ options.IgnoreAttributeOrder,
                                            options.IgnoreWhitespace,
                                            options.IgnoreComments },
                      false);
            !error.empty())
        {
            result.Status = SnapshotStatus::kParseError;
            result.Message = "actual XML is invalid: " + error;
            return result;
        }

        result.File
            = options.Directory / (std::string(name) + options.Extension);
        const std::string formatted = SerializeXml(parsedActual);
        result.Actual = actualXml;

        const Detail::SnapshotComparer compare
            = [&](const std::string &stored) {
                  return CompareXmlStructure(stored,
                                             actualXml,
                                             options.IgnoreAttributeOrder,
                                             options.IgnoreWhitespace,
                                             options.IgnoreComments);
              };
        return Detail::RunSnapshot(
            options.UpdateMode,
            std::move(result),
            compare,
            [&] {
                return PreferFormatted(formatted, actualXml, compare);
            });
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
                result.Message
                    = "binary differs at offset " + FormatHexOffset(offset)
                      + ": expected " + FormatHexByte(expectedBytes[offset])
                      + ", got " + FormatHexByte(actualBytes[offset])
                      + " (sizes: expected "
                      + std::to_string(expectedBytes.size()) + " bytes, got "
                      + std::to_string(actualBytes.size()) + " bytes)";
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
        result.Actual = BytesToString(actualBytes);
        result.ActualSize = actualBytes.size();

        std::string rawActual = result.Actual;
        return Detail::RunSnapshot(
            options.UpdateMode,
            std::move(result),
            [&](const std::string &stored) {
                return CompareBinaryData(StringToBytes(stored), actualBytes);
            },
            [&] {
                return rawActual;
            });
    }
} // namespace Canonique::Catch3
