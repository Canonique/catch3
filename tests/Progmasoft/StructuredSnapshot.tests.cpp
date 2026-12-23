// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Catch3/Assertions.hpp>
#include <Progmasoft/Catch3/IsolatedFilesystem.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/Snapshot.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using Progmasoft::Catch3::BinarySnapshotOptions;
using Progmasoft::Catch3::CompareBinaryData;
using Progmasoft::Catch3::CompareBinarySnapshot;
using Progmasoft::Catch3::CompareJsonSnapshot;
using Progmasoft::Catch3::CompareJsonStructure;
using Progmasoft::Catch3::CompareXmlSnapshot;
using Progmasoft::Catch3::CompareXmlStructure;
using Progmasoft::Catch3::IsolatedFilesystem;
using Progmasoft::Catch3::JsonSnapshotOptions;
using Progmasoft::Catch3::SnapshotStatus;
using Progmasoft::Catch3::SnapshotUpdateMode;
using Progmasoft::Catch3::XmlSnapshotOptions;

TEST_CASE("JSON structural comparison ignores key order and formatting by default",
          "[progmasoft][snapshot][structured]")
{
    const auto matched = CompareJsonStructure(
        R"({"b": [1, 2], "a": {"y": true, "x": "ok"}})",
        "{\n  \"a\": {\n    \"x\": \"ok\",\n    \"y\": true\n  },\n  \"b\": [1, 2]\n}\n");
    CHECK(matched.Status == SnapshotStatus::kMatched);
    CHECK(matched.Succeeded());

    // Strict key order detects reordered keys.
    const auto orderedMismatch = CompareJsonStructure(
        R"({"a": 1, "b": 2})", R"({"b": 2, "a": 1})", false);
    CHECK(orderedMismatch.Status == SnapshotStatus::kMismatched);
    CHECK(orderedMismatch.DifferencePath == "$.a");
    CHECK_THAT(orderedMismatch.Message, ContainsSubstring("key order"));

    // Number tolerance permits bounded floating-point differences.
    const auto withinTol = CompareJsonStructure(
        R"({"pi": 3.14159})", R"({"pi": 3.14160})", true, 0.001);
    CHECK(withinTol.Status == SnapshotStatus::kMatched);
    const auto outsideTol = CompareJsonStructure(
        R"({"pi": 3.14159})", R"({"pi": 3.15})", true, 0.001);
    CHECK(outsideTol.Status == SnapshotStatus::kMismatched);
    CHECK(outsideTol.DifferencePath == "$.pi");
}

TEST_CASE("JSON structural comparison reports exact paths and parse errors",
          "[progmasoft][snapshot][structured]")
{
    const auto nested = CompareJsonStructure(
        R"({"users": [{"role": "admin"}, {"role": "editor"}]})",
        R"({"users": [{"role": "admin"}, {"role": "guest"}]})");
    CHECK(nested.Status == SnapshotStatus::kMismatched);
    CHECK(nested.DifferencePath == "$.users[1].role");

    const auto missing = CompareJsonStructure(
        R"({"a": 1, "b": 2})", R"({"a": 1})");
    CHECK(missing.Status == SnapshotStatus::kMismatched);
    CHECK(missing.DifferencePath == "$.b");
    CHECK_THAT(missing.Message, ContainsSubstring("missing key"));

    const auto extra = CompareJsonStructure(
        R"({"a": 1})", R"({"a": 1, "extra": true})");
    CHECK(extra.Status == SnapshotStatus::kMismatched);
    CHECK(extra.DifferencePath == "$.extra");
    CHECK_THAT(extra.Message, ContainsSubstring("unexpected key"));

    const auto arrayLen = CompareJsonStructure(
        R"({"items": [1, 2, 3]})", R"({"items": [1, 2]})");
    CHECK(arrayLen.Status == SnapshotStatus::kMismatched);
    CHECK(arrayLen.DifferencePath == "$.items");
    CHECK_THAT(arrayLen.Message, ContainsSubstring("array length"));

    const auto invalid = CompareJsonStructure(R"({"a": 1})", "{bad json");
    CHECK(invalid.Status == SnapshotStatus::kParseError);

    const auto badTol = CompareJsonStructure(
        "{}", "{}", true, -1.0);
    CHECK(badTol.Status == SnapshotStatus::kInvalidOptions);
    const auto nanTol = CompareJsonStructure(
        "{}", "{}", true, std::numeric_limits<double>::quiet_NaN());
    CHECK(nanTol.Status == SnapshotStatus::kInvalidOptions);
}

TEST_CASE("JSON file snapshots create, match, reject drift, and update explicitly",
          "[progmasoft][snapshot][structured]")
{
    const IsolatedFilesystem fs;
    JsonSnapshotOptions createOptions;
    createOptions.Directory = fs.Root();
    createOptions.UpdateMode = SnapshotUpdateMode::kCreateMissing;

    const auto created = CompareJsonSnapshot(
        "user", R"({"z": 2, "a": 1})", createOptions);
    REQUIRE(created.Status == SnapshotStatus::kCreated);
    CHECK(fs.Exists("user.json"));

    JsonSnapshotOptions verifyOptions;
    verifyOptions.Directory = fs.Root();
    CATCH3_CHECK_JSON_SNAPSHOT("user", R"({"a": 1, "z": 2})", verifyOptions);
    CATCH3_REQUIRE_JSON_SNAPSHOT("user", R"({"a":1,"z":2})", verifyOptions);

    const auto drifted
        = CompareJsonSnapshot("user", R"({"a": 1, "z": 3})", verifyOptions);
    CHECK(drifted.Status == SnapshotStatus::kMismatched);
    CHECK(drifted.DifferencePath == "$.z");

    JsonSnapshotOptions updateOptions;
    updateOptions.Directory = fs.Root();
    updateOptions.UpdateMode = SnapshotUpdateMode::kAlways;
    const auto updated
        = CompareJsonSnapshot("user", R"({"a": 1, "z": 3})", updateOptions);
    CHECK(updated.Status == SnapshotStatus::kUpdated);
    CATCH3_CHECK_JSON_SNAPSHOT("user", R"({"z": 3, "a": 1})", verifyOptions);
}

TEST_CASE("XML structural comparison ignores attribute order, whitespace, and comments",
          "[progmasoft][snapshot][structured]")
{
    const auto matched = CompareXmlStructure(
        R"(<report id="1" status="ok"><!-- note --><item>hello</item></report>)",
        "<report status=\"ok\" id=\"1\">\n  <item>  hello  </item>\n</report>\n");
    CHECK(matched.Status == SnapshotStatus::kMatched);
    CHECK(matched.Succeeded());

    // Strict attribute order catches swapped attributes.
    const auto attrOrder = CompareXmlStructure(
        R"(<report id="1" status="ok"/>)",
        R"(<report status="ok" id="1"/>)",
        false);
    CHECK(attrOrder.Status == SnapshotStatus::kMismatched);
    CHECK(attrOrder.DifferencePath == "/report[1]@id");

    // Strict comments mode catches missing comments.
    const auto commentsDiff = CompareXmlStructure(
        R"(<report><!-- note --><item>a</item></report>)",
        R"(<report><item>a</item></report>)",
        true,
        true,
        false);
    CHECK(commentsDiff.Status == SnapshotStatus::kMismatched);

    // Attribute value mismatch reports exact element and attribute.
    const auto attrVal = CompareXmlStructure(
        R"(<report><suite name="core" passed="true"/></report>)",
        R"(<report><suite name="core" passed="false"/></report>)");
    CHECK(attrVal.Status == SnapshotStatus::kMismatched);
    CHECK(attrVal.DifferencePath == "/report[1]/suite[1]@passed");

    // Malformed XML returns kParseError.
    const auto invalid = CompareXmlStructure("<ok/>", "<broken");
    CHECK(invalid.Status == SnapshotStatus::kParseError);
}

TEST_CASE("XML file snapshots work with macros and explicit update modes",
          "[progmasoft][snapshot][structured]")
{
    const IsolatedFilesystem fs;
    XmlSnapshotOptions createOptions;
    createOptions.Directory = fs.Root();
    createOptions.UpdateMode = SnapshotUpdateMode::kCreateMissing;

    const auto created = CompareXmlSnapshot(
        "suite", R"(<suite b="2" a="1"><case>ok</case></suite>)", createOptions);
    REQUIRE(created.Status == SnapshotStatus::kCreated);
    CHECK(fs.Exists("suite.xml"));

    XmlSnapshotOptions verifyOptions;
    verifyOptions.Directory = fs.Root();
    CATCH3_CHECK_XML_SNAPSHOT(
        "suite",
        "<suite a=\"1\" b=\"2\">\n  <case>ok</case>\n</suite>",
        verifyOptions);
    CATCH3_REQUIRE_XML_SNAPSHOT(
        "suite", R"(<suite a="1" b="2"><case>ok</case></suite>)", verifyOptions);
}

TEST_CASE("Binary snapshots report exact byte offsets and sizes",
          "[progmasoft][snapshot][structured]")
{
    const std::vector<std::uint8_t> expected{ 0x00, 0x10, 0x20, 0x30, 0xFF };
    const std::vector<std::uint8_t> altered{ 0x00, 0x10, 0x21, 0x30, 0xFF };
    const std::vector<std::uint8_t> shorter{ 0x00, 0x10, 0x20 };

    const auto matched = CompareBinaryData(expected, expected);
    CHECK(matched.Status == SnapshotStatus::kMatched);
    CHECK(matched.ExpectedSize == 5);
    CHECK(matched.ActualSize == 5);

    const auto byteDiff = CompareBinaryData(expected, altered);
    CHECK(byteDiff.Status == SnapshotStatus::kMismatched);
    CHECK(byteDiff.DifferenceOffset == 2);
    CHECK_THAT(byteDiff.Message, ContainsSubstring("0x0002 (2)"));
    CHECK_THAT(byteDiff.Message, ContainsSubstring("0x20"));
    CHECK_THAT(byteDiff.Message, ContainsSubstring("0x21"));

    const auto lengthDiff = CompareBinaryData(expected, shorter);
    CHECK(lengthDiff.Status == SnapshotStatus::kMismatched);
    CHECK(lengthDiff.DifferenceOffset == 3);
    CHECK(lengthDiff.ExpectedSize == 5);
    CHECK(lengthDiff.ActualSize == 3);

    const IsolatedFilesystem fs;
    BinarySnapshotOptions createOptions;
    createOptions.Directory = fs.Root();
    createOptions.UpdateMode = SnapshotUpdateMode::kCreateMissing;
    const auto created = CompareBinarySnapshot("packet", expected, createOptions);
    REQUIRE(created.Status == SnapshotStatus::kCreated);
    CHECK(fs.Exists("packet.bin"));

    BinarySnapshotOptions verifyOptions;
    verifyOptions.Directory = fs.Root();
    CATCH3_CHECK_BINARY_SNAPSHOT("packet", expected, verifyOptions);
    CATCH3_REQUIRE_BINARY_SNAPSHOT("packet", expected, verifyOptions);

    const auto fileDiff = CompareBinarySnapshot("packet", altered, verifyOptions);
    CHECK(fileDiff.Status == SnapshotStatus::kMismatched);
    CHECK(fileDiff.DifferenceOffset == 2);
}
