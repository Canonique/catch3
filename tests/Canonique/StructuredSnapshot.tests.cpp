// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/StructuredSnapshot.hpp>
#include <Progmasoft/Catch3/Assertions.hpp>
#include <Canonique/Catch3/IsolatedFilesystem.hpp>
#include <Progmasoft/Catch3/Matchers/String.hpp>
#include <Progmasoft/Catch3/Snapshot.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>

#include <cstdint>
#include <limits>
#include <string>
#include <vector>

using Catch::Matchers::ContainsSubstring;
using Canonique::Catch3::BinarySnapshotOptions;
using Canonique::Catch3::CompareBinaryData;
using Canonique::Catch3::CompareBinarySnapshot;
using Canonique::Catch3::CompareJsonSnapshot;
using Canonique::Catch3::CompareJsonStructure;
using Canonique::Catch3::CompareXmlSnapshot;
using Canonique::Catch3::CompareXmlStructure;
using Canonique::Catch3::IsolatedFilesystem;
using Canonique::Catch3::JsonSnapshotOptions;
using Progmasoft::Catch3::SnapshotStatus;
using Progmasoft::Catch3::SnapshotUpdateMode;
using Canonique::Catch3::XmlSnapshotOptions;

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

namespace
{
    [[nodiscard]] XmlSnapshotOptions
    StrictXml(const IsolatedFilesystem &fs)
    {
        XmlSnapshotOptions options;
        options.Directory = fs.Root();
        options.UpdateMode = SnapshotUpdateMode::kCreateMissing;
        options.IgnoreAttributeOrder = false;
        options.IgnoreWhitespace = false;
        options.IgnoreComments = false;
        return options;
    }
} // namespace

TEST_CASE("A just written XML snapshot compares equal",
          "[progmasoft][snapshot][structured]")
{
    const IsolatedFilesystem fs;
    XmlSnapshotOptions strict = StrictXml(fs);
    XmlSnapshotOptions lenient = strict;
    lenient.IgnoreWhitespace = true;
    lenient.IgnoreComments = true;

    const std::vector<std::string> documents{
        "<a><b/><c>text</c></a>",
        "<a>\n  <b />\n</a>\n",
        "<p>Hello <b>big</b> <i>world</i></p>",
        "<p>  padded  </p>",
        "<a><!-- note --><![CDATA[ x < y ]]></a>",
        R"(<?style href="a"?><a xml:space="preserve"> <b/> </a>)",
        "<a>one<!-- c -->two</a>",
    };
    int index = 0;
    for (const auto &document : documents)
    {
        for (const auto *options : { &strict, &lenient })
        {
            const auto name = "doc" + std::to_string(index++);
            INFO(document);
            const auto created
                = CompareXmlSnapshot(name, document, *options);
            REQUIRE(created.Status == SnapshotStatus::kCreated);
            const auto again = CompareXmlSnapshot(name, document, *options);
            INFO(again.Message);
            CHECK(again.Status == SnapshotStatus::kMatched);
        }
    }
}

TEST_CASE("XML comparison keeps the whitespace of mixed content",
          "[progmasoft][snapshot][structured]")
{
    CHECK(CompareXmlStructure("<p>Hello <b>x</b> world</p>",
                              "<p>Hello<b>x</b>world</p>")
              .Status
          == SnapshotStatus::kMismatched);
    CHECK(CompareXmlStructure("<p><b>a</b> <b>b</b>.</p>",
                              "<p><b>a</b><b>b</b>.</p>")
              .Status
          == SnapshotStatus::kMismatched);
    // Indentation between elements and around the only text does not count.
    CHECK(CompareXmlStructure("<a>\n  <b> x </b>\n</a>", "<a><b>x</b></a>")
              .Succeeded());
    CHECK(CompareXmlStructure("<a><![CDATA[ x ]]></a>", "<a>x</a>").Status
          == SnapshotStatus::kMismatched);
}

TEST_CASE("XML comparison sees processing instructions",
          "[progmasoft][snapshot][structured]")
{
    const auto target = CompareXmlStructure("<a><?first x?></a>",
                                            "<a><?second x?></a>");
    CHECK(target.Status == SnapshotStatus::kMismatched);
    CHECK_THAT(target.Message, ContainsSubstring("first"));
    CHECK(CompareXmlStructure("<a><?p x?></a>", "<a><?p y?></a>").Status
          == SnapshotStatus::kMismatched);
    CHECK(CompareXmlStructure("<?p x?><a/>", "<a/>").Status
          == SnapshotStatus::kMismatched);
    // The XML declaration is not compared.
    CHECK(CompareXmlStructure("<?xml version=\"1.0\"?><a/>", "<a/>")
              .Succeeded());
}

TEST_CASE("XML paths number an element among siblings of its name",
          "[progmasoft][snapshot][structured]")
{
    const auto result = CompareXmlStructure(
        "<a><b/><c/><b v=\"1\"/></a>", "<a><b/><c/><b v=\"2\"/></a>");
    CHECK(result.Status == SnapshotStatus::kMismatched);
    CHECK(result.DifferencePath == "/a[1]/b[2]@v");
}

TEST_CASE("XML comparison rejects documents without a single root",
          "[progmasoft][snapshot][structured]")
{
    for (const char *document :
         { "<a/><b/>", "<a/>text", "text<a/>", "<!-- only -->", "" })
    {
        INFO(document);
        CHECK(CompareXmlStructure("<a/>", document).Status
              == SnapshotStatus::kParseError);
    }
    std::string deep;
    for (int level = 0; level < 100000; ++level)
    {
        deep += "<a>";
    }
    for (int level = 0; level < 100000; ++level)
    {
        deep += "</a>";
    }
    CHECK(CompareXmlStructure(deep, deep).Status
          == SnapshotStatus::kParseError);
}

TEST_CASE("XML comparison accepts a byte order mark and a document type",
          "[progmasoft][snapshot][structured]")
{
    CHECK(CompareXmlStructure(
              "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<!DOCTYPE a [ "
              "<!ELEMENT a EMPTY> ]>\n<a/>\n",
              "\xEF\xBB\xBF<a/>")
              .Succeeded());
}

TEST_CASE("JSON numbers are compared by their decimal value",
          "[progmasoft][snapshot][structured]")
{
    CHECK(CompareJsonStructure("9007199254740993", "9007199254740992").Status
          == SnapshotStatus::kMismatched);
    CHECK(CompareJsonStructure("18446744073709551616",
                               "18446744073709551617")
              .Status
          == SnapshotStatus::kMismatched);
    CHECK(CompareJsonStructure("0.1", "0.1000000000000000000001").Status
          == SnapshotStatus::kMismatched);
    CHECK(CompareJsonStructure("1e400", "1e401").Status
          == SnapshotStatus::kMismatched);
    CHECK(CompareJsonStructure("[1, 1.50, 100, -0]", "[1.0, 1.5, 1e2, 0]")
              .Succeeded());
    CHECK(CompareJsonStructure("NaN", "NaN").Status
          == SnapshotStatus::kParseError);
    // A tolerance is for the difference, also between large integers.
    CHECK(CompareJsonStructure(
              "9007199254740993", "9007199254740992", true, 0.5)
              .Status
          == SnapshotStatus::kMismatched);
    CHECK(CompareJsonStructure(
              "9007199254740993", "9007199254740992", true, 1.0)
              .Succeeded());
}

TEST_CASE("JSON snapshots keep numbers and end with one newline",
          "[progmasoft][snapshot][structured]")
{
    const IsolatedFilesystem fs;
    JsonSnapshotOptions options;
    options.Directory = fs.Root();
    options.UpdateMode = SnapshotUpdateMode::kCreateMissing;
    const std::string document
        = R"({"id": 9007199254740993, "huge": 1e400, "pi": 3.10})";

    REQUIRE(CompareJsonSnapshot("numbers", document, options).Status
            == SnapshotStatus::kCreated);
    CHECK(CompareJsonSnapshot("numbers", document, options).Status
          == SnapshotStatus::kMatched);
    const auto stored = fs.ReadFile("numbers.json");
    CHECK_THAT(stored, ContainsSubstring("9007199254740993"));
    CHECK_THAT(stored, ContainsSubstring("1e400"));
    CHECK(stored.find_last_not_of('\n') + 2 == stored.size());
}

TEST_CASE("Updating rewrites a snapshot that cannot be parsed",
          "[progmasoft][snapshot][structured]")
{
    const IsolatedFilesystem fs;
    fs.WriteFile("broken.json", "{ not json");
    fs.WriteFile("broken.xml", "<a><b></a>");
    JsonSnapshotOptions json;
    json.Directory = fs.Root();
    XmlSnapshotOptions xml;
    xml.Directory = fs.Root();

    const auto refused = CompareJsonSnapshot("broken", "{}", json);
    CHECK(refused.Status == SnapshotStatus::kParseError);
    CHECK_THAT(refused.Message, ContainsSubstring("broken.json"));

    json.UpdateMode = SnapshotUpdateMode::kAlways;
    xml.UpdateMode = SnapshotUpdateMode::kAlways;
    CHECK(CompareJsonSnapshot("broken", "{}", json).Status
          == SnapshotStatus::kUpdated);
    CHECK(CompareXmlSnapshot("broken", "<a/>", xml).Status
          == SnapshotStatus::kUpdated);
}
