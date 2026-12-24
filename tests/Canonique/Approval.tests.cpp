// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Canonique/Catch3/Approval.hpp>
#include <Progmasoft/Catch3/Assertions.hpp>
#include <Canonique/Catch3/GoldenMaster.hpp>
#include <Canonique/Catch3/IsolatedFilesystem.hpp>
#include <Progmasoft/Catch3/Runner.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>
#include <Canonique/Runner/ApprovalPromotion.hpp>
#include <Progmasoft/Runner/Options.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

    using namespace Canonique::Catch3;
    using Progmasoft::Catch3::RunTests;
    namespace Promotion = Canonique::Catch3::Runner;
    namespace Cli = Progmasoft::Catch3::Runner;

    [[nodiscard]] std::string ReadWholeFile( const std::filesystem::path& file ) {
        std::ifstream input( file, std::ios::binary );
        REQUIRE( input.good() );
        return std::string( ( std::istreambuf_iterator<char>( input ) ),
                            std::istreambuf_iterator<char>() );
    }

} // namespace

TEST_CASE( "Approval testing writes received output, promotes it, and removes stale received files",
           "[progmasoft][approval]" ) {
    const IsolatedFilesystem workspace;

    ApprovalOptions options;
    options.Directory = workspace.Path( "approvals" );
    options.Format = ApprovalFormat::kText;
    options.Scrubbers.push_back(
        ReplaceSubstringScrubber( "2026-12-23T19:00:00Z", "<TIMESTAMP>" ) );
    options.Scrubbers.push_back( StripTrailingWhitespaceScrubber() );

    const auto missing = VerifyApproval(
        "report", "date: 2026-12-23T19:00:00Z   \r\nstatus: ok  \r\n", options );
    REQUIRE( missing.Status == ApprovalStatus::kMissingApproved );
    REQUIRE_FALSE( missing.Succeeded() );
    REQUIRE( std::filesystem::exists( missing.ReceivedFile ) );
    REQUIRE_FALSE( std::filesystem::exists( missing.ApprovedFile ) );
    CHECK( ReadWholeFile( missing.ReceivedFile ) ==
           "date: <TIMESTAMP>\nstatus: ok\n" );
    CHECK( missing.Message.find( "--approve=" ) != std::string::npos );

    const auto dryRun = ApproveReceivedFiles( options.Directory, true );
    REQUIRE( dryRun.Succeeded() );
    REQUIRE( dryRun.DryRun );
    REQUIRE( dryRun.Promoted.size() == 1 );
    CHECK( std::filesystem::exists( missing.ReceivedFile ) );
    CHECK_FALSE( std::filesystem::exists( missing.ApprovedFile ) );

    const auto promoted = ApproveReceivedFiles( options.Directory, false );
    REQUIRE( promoted.Succeeded() );
    REQUIRE_FALSE( promoted.DryRun );
    REQUIRE( promoted.Promoted.size() == 1 );
    CHECK_FALSE( std::filesystem::exists( missing.ReceivedFile ) );
    CHECK( std::filesystem::exists( missing.ApprovedFile ) );

    // Matching output succeeds and cleans up any stale received artifact.
    CATCH3_CHECK_APPROVAL(
        "report", "date: 2026-12-23T19:00:00Z\nstatus: ok\n", options );

    // Drift writes a new .received file without mutating .approved.
    const auto drifted = VerifyApproval(
        "report", "date: 2026-12-23T19:00:00Z\nstatus: changed\n", options );
    REQUIRE( drifted.Status == ApprovalStatus::kMismatched );
    REQUIRE( std::filesystem::exists( drifted.ReceivedFile ) );
    CHECK( ReadWholeFile( drifted.ApprovedFile ) ==
           "date: <TIMESTAMP>\nstatus: ok\n" );
    CHECK( ReadWholeFile( drifted.ReceivedFile ) ==
           "date: <TIMESTAMP>\nstatus: changed\n" );

    // Matching again removes the stale .received file automatically.
    const auto recovered = VerifyApproval(
        "report", "date: 2026-12-23T19:00:00Z\nstatus: ok\n", options );
    REQUIRE( recovered.Succeeded() );
    CHECK_FALSE( std::filesystem::exists( drifted.ReceivedFile ) );
}

TEST_CASE( "Approval testing supports JSON, XML, and binary payloads",
           "[progmasoft][approval]" ) {
    const IsolatedFilesystem workspace;

    SECTION( "JSON structural approval" ) {
        ApprovalOptions options;
        options.Directory = workspace.Path( "json" );
        options.Format = ApprovalFormat::kJson;
        options.NumberTolerance = 1e-4;

        const auto initial =
            VerifyApproval( "payload", R"({"b": 2, "a": 1.0})", options );
        REQUIRE( initial.Status == ApprovalStatus::kMissingApproved );
        REQUIRE( ApproveReceivedFiles( options.Directory ).Succeeded() );

        CATCH3_REQUIRE_APPROVAL(
            "payload", R"({"a": 1.00001, "b": 2})", options );

        const auto badJson = VerifyApproval( "payload", "{broken", options );
        CHECK( badJson.Status == ApprovalStatus::kParseError );
    }

    SECTION( "XML structural approval" ) {
        ApprovalOptions options;
        options.Directory = workspace.Path( "xml" );
        options.Format = ApprovalFormat::kXml;

        const auto initial = VerifyApproval(
            "doc", R"(<root a="1" b="2"><!-- note --><item>ok</item></root>)",
            options );
        REQUIRE( initial.Status == ApprovalStatus::kMissingApproved );
        REQUIRE( ApproveReceivedFiles( options.Directory ).Succeeded() );

        CATCH3_REQUIRE_APPROVAL(
            "doc", "<root b=\"2\" a=\"1\">\n  <item>ok</item>\n</root>",
            options );
    }

    SECTION( "Binary approval" ) {
        ApprovalOptions options;
        options.Directory = workspace.Path( "bin" );
        options.Format = ApprovalFormat::kBinary;

        const std::vector<std::uint8_t> bytes{ 0x00U, 0x42U, 0xFFU };
        const auto initial = VerifyBinaryApproval( "frame", bytes, options );
        REQUIRE( initial.Status == ApprovalStatus::kMissingApproved );
        REQUIRE( ApproveReceivedFiles( options.Directory ).Succeeded() );

        CATCH3_REQUIRE_BINARY_APPROVAL( "frame", bytes, options );

        const std::vector<std::uint8_t> mutated{ 0x00U, 0x43U, 0xFFU };
        const auto diff = VerifyBinaryApproval( "frame", mutated, options );
        REQUIRE( diff.Status == ApprovalStatus::kMismatched );
        CHECK( diff.Comparison.DifferenceOffset == 1 );
        CHECK( std::filesystem::exists( diff.ReceivedFile ) );
    }
}

TEST_CASE( "Approval testing rejects unsafe names, extensions, and symlinks",
           "[progmasoft][approval]" ) {
    const IsolatedFilesystem workspace;
    ApprovalOptions options;
    options.Directory = workspace.Path( "safe" );

    CHECK( VerifyApproval( "../escape", "x", options ).Status ==
           ApprovalStatus::kInvalidName );

    options.Extension = "txt";
    CHECK( VerifyApproval( "ok", "x", options ).Status ==
           ApprovalStatus::kInvalidOptions );

    options.Extension = ".txt";
    options.Format = ApprovalFormat::kBinary;
    CHECK( VerifyApproval( "ok", "x", options ).Status ==
           ApprovalStatus::kInvalidOptions );

    options.Format = ApprovalFormat::kJson;
    options.NumberTolerance = -1.0;
    CHECK( VerifyApproval( "ok", "{}", options ).Status ==
           ApprovalStatus::kInvalidOptions );

#if !defined( _WIN32 )
    options.Format = ApprovalFormat::kText;
    options.NumberTolerance = 0.0;
    std::filesystem::create_directories( options.Directory );
    const auto target = workspace.WriteFile( "target.txt", "secret" );
    const auto linkPath = options.Directory / "link.approved.txt";
    std::filesystem::create_symlink( target, linkPath );
    CHECK( VerifyApproval( "link", "secret", options ).Status ==
           ApprovalStatus::kIoError );
#endif
}

TEST_CASE( "Runner CLI parses and executes --approve and --approve-dry-run",
           "[progmasoft][approval][runner]" ) {
    SECTION( "Option parsing" ) {
        const auto defaultDir = Cli::ParseOptions( { "--approve" } );
        REQUIRE( defaultDir );
        CHECK( defaultDir->mode == Cli::Mode::kApprove );
        CHECK( defaultDir->approveDirectory == "." );
        CHECK_FALSE( defaultDir->approveDryRun );

        const auto customDir = Cli::ParseOptions(
            { "--approve=tests/approvals", "--approve-dry-run" } );
        REQUIRE( customDir );
        CHECK( customDir->mode == Cli::Mode::kApprove );
        CHECK( customDir->approveDirectory == "tests/approvals" );
        CHECK( customDir->approveDryRun );

        const auto emptyDir = Cli::ParseOptions( { "--approve=" } );
        CHECK_FALSE( emptyDir );

        const auto dryRunAlone =
            Cli::ParseOptions( { "--approve-dry-run" } );
        CHECK_FALSE( dryRunAlone );
    }

    SECTION( "ApprovedPathForReceived mapping" ) {
        const auto mapped = Promotion::ApprovedPathForReceived(
            std::filesystem::path( "dir/suite.case.received.json" ) );
        REQUIRE( mapped.has_value() );
        CHECK( *mapped ==
               std::filesystem::path( "dir/suite.case.approved.json" ) );
        CHECK_FALSE(
            Promotion::ApprovedPathForReceived( "dir/.received.txt" ).has_value() );
        CHECK_FALSE(
            Promotion::ApprovedPathForReceived( "dir/a.received." ).has_value() );
        CHECK_FALSE(
            Promotion::ApprovedPathForReceived( "dir/a.approved.txt" )
                .has_value() );
    }

    SECTION( "End-to-end RunTests --approve" ) {
        const IsolatedFilesystem workspace;
        const auto approvalsDir = workspace.Path( "nested" );

        ApprovalOptions options;
        options.Directory = approvalsDir / "sub";
        const auto pending = VerifyApproval( "cli_case", "hello\n", options );
        REQUIRE( pending.Status == ApprovalStatus::kMissingApproved );

        [[maybe_unused]] const int dryExit = RunTests(
            { "tests", "--approve=" + approvalsDir.string(),
              "--approve-dry-run" } );
        CHECK( dryExit == 0 );
        CHECK( std::filesystem::exists( pending.ReceivedFile ) );
        CHECK_FALSE( std::filesystem::exists( pending.ApprovedFile ) );

        [[maybe_unused]] const int promoteExit =
            RunTests( { "tests", "--approve=" + approvalsDir.string() } );
        CHECK( promoteExit == 0 );
        CHECK_FALSE( std::filesystem::exists( pending.ReceivedFile ) );
        REQUIRE( std::filesystem::exists( pending.ApprovedFile ) );
        CHECK( ReadWholeFile( pending.ApprovedFile ) == "hello\n" );

        [[maybe_unused]] const int missingDirExit = RunTests(
            { "tests",
              "--approve=" + workspace.Path( "does-not-exist" ).string() } );
        CHECK( missingDirExit != 0 );
    }
}

TEST_CASE( "Golden master records batches and detects drift across refactors",
           "[progmasoft][approval][golden-master]" ) {
    const IsolatedFilesystem workspace;
    const std::vector<GoldenMasterCase<int>> cases{
        { "zero", 0 },
        { "small", 7 },
        { "large", 42 },
    };

    const auto legacyFormatter = []( int value ) {
        return R"({"input": )" + std::to_string( value ) + R"(, "doubled": )" +
               std::to_string( value * 2 ) + "}";
    };

    GoldenMasterOptions options;
    options.Directory = workspace.Path( "golden" );
    options.Format = ApprovalFormat::kJson;
    options.Mode = GoldenMasterMode::kRecordMissing;

    const auto recorded = VerifyGoldenMaster( cases, legacyFormatter, options );
    REQUIRE( recorded.Succeeded() );
    CHECK( recorded.Total == 3 );
    CHECK( recorded.Recorded == 3 );
    CHECK( recorded.Matched == 0 );

    // Equivalent refactor with different JSON key order passes verification.
    options.Mode = GoldenMasterMode::kVerify;
    const auto refactoredFormatter = []( int value ) {
        return R"({"doubled": )" + std::to_string( value * 2 ) +
               R"(, "input": )" + std::to_string( value ) + "}";
    };
    CATCH3_REQUIRE_GOLDEN_MASTER( cases, refactoredFormatter, options );

    // A regression in one input case is detected and writes .received for it.
    const auto buggyFormatter = []( int value ) {
        const int out = value == 7 ? 15 : value * 2;
        return R"({"input": )" + std::to_string( value ) + R"(, "doubled": )" +
               std::to_string( out ) + "}";
    };
    const auto drifted = VerifyGoldenMaster( cases, buggyFormatter, options );
    REQUIRE_FALSE( drifted.Succeeded() );
    CHECK( drifted.Total == 3 );
    CHECK( drifted.Matched == 2 );
    CHECK( drifted.Mismatched == 1 );
    CHECK( drifted.Errors == 0 );
    CHECK( drifted.Describe().find( "small" ) != std::string::npos );
    CHECK( std::filesystem::exists( options.Directory / "small.received.json" ) );

    // Promoting via --approve updates the drifted baseline.
    REQUIRE( ApproveReceivedFiles( options.Directory ).Succeeded() );
    const auto afterApprove =
        VerifyGoldenMaster( cases, buggyFormatter, options );
    CHECK( afterApprove.Succeeded() );
    CHECK( afterApprove.Matched == 3 );

    // Duplicate case names are reported as errors.
    const std::vector<GoldenMasterCase<int>> duplicateCases{
        { "same", 1 },
        { "same", 2 },
    };
    const auto duplicateResult =
        VerifyGoldenMaster( duplicateCases, legacyFormatter, options );
    CHECK_FALSE( duplicateResult.Succeeded() );
    CHECK( duplicateResult.Errors == 1 );
}

TEST_CASE( "Golden master supports binary batches and kRecordAll",
           "[progmasoft][approval][golden-master]" ) {
    const IsolatedFilesystem workspace;
    const std::vector<GoldenMasterCase<std::uint8_t>> cases{
        { "one", 0x10U },
        { "two", 0x20U },
    };

    GoldenMasterOptions options;
    options.Directory = workspace.Path( "golden-bin" );
    options.Format = ApprovalFormat::kBinary;
    options.Mode = GoldenMasterMode::kRecordAll;

    const auto v1 = []( std::uint8_t seed ) {
        return std::vector<std::uint8_t>{ seed, static_cast<std::uint8_t>( seed + 1U ) };
    };
    const auto first = VerifyGoldenMaster( cases, v1, options );
    REQUIRE( first.Succeeded() );
    CHECK( first.Recorded == 2 );

    options.Mode = GoldenMasterMode::kVerify;
    CATCH3_CHECK_GOLDEN_MASTER( cases, v1, options );

    const auto v2 = []( std::uint8_t seed ) {
        return std::vector<std::uint8_t>{ seed, static_cast<std::uint8_t>( seed + 2U ) };
    };
    options.Mode = GoldenMasterMode::kRecordAll;
    const auto updated = VerifyGoldenMaster( cases, v2, options );
    REQUIRE( updated.Succeeded() );
    CHECK( updated.Recorded == 2 );

    options.Mode = GoldenMasterMode::kVerify;
    CATCH3_REQUIRE_GOLDEN_MASTER( cases, v2, options );
}

namespace {
    void WriteWholeFile( const std::filesystem::path& file,
                         const std::string& contents ) {
        std::ofstream output( file, std::ios::binary | std::ios::trunc );
        output << contents;
        output.close();
        REQUIRE( output.good() );
    }
} // namespace

TEST_CASE( "A failed verification leaves no received file of an earlier run",
           "[progmasoft][approval]" ) {
    const IsolatedFilesystem workspace;
    ApprovalOptions options;
    options.Directory = workspace.Root();
    options.Format = ApprovalFormat::kJson;

    const auto drifted = VerifyApproval( "report", R"({"a":1})", options );
    REQUIRE( std::filesystem::exists( drifted.ReceivedFile ) );
    const auto broken = VerifyApproval( "report", "{ broken", options );
    CHECK( broken.Status == ApprovalStatus::kParseError );
    CHECK_FALSE( std::filesystem::exists( drifted.ReceivedFile ) );

    // Also with an approved file that cannot be parsed.
    WriteWholeFile( drifted.ApprovedFile, "{ broken" );
    WriteWholeFile( drifted.ReceivedFile, R"({"old":true})" );
    const auto unreadable = VerifyApproval( "report", R"({"a":2})", options );
    CHECK( unreadable.Status == ApprovalStatus::kParseError );
    CHECK_FALSE( std::filesystem::exists( drifted.ReceivedFile ) );
}

TEST_CASE( "A golden master case that throws leaves no earlier received file",
           "[progmasoft][approval][golden-master]" ) {
    const IsolatedFilesystem workspace;
    GoldenMasterOptions options;
    options.Directory = workspace.Root();
    workspace.WriteFile( "case.received.txt", "output of an earlier run" );

    const std::vector<GoldenMasterCase<int>> cases{ { "case", 1 } };
    CHECK_THROWS( VerifyGoldenMaster(
        cases,
        []( int ) -> std::string { throw std::runtime_error( "producer" ); },
        options ) );
    CHECK_FALSE( workspace.Exists( "case.received.txt" ) );
}

TEST_CASE( "Recording all golden masters stores the output of this run",
           "[progmasoft][approval][golden-master]" ) {
    const IsolatedFilesystem workspace;
    GoldenMasterOptions options;
    options.Directory = workspace.Root();
    options.Format = ApprovalFormat::kJson;
    options.Mode = GoldenMasterMode::kRecordAll;
    workspace.WriteFile( "case.approved.json", R"({"b":1,"a":2})" );

    const std::vector<GoldenMasterCase<int>> cases{ { "case", 1 } };
    std::string output = R"({"a":2,"b":1})";
    const auto recorded = VerifyGoldenMaster(
        cases, [&]( int ) { return output; }, options );
    REQUIRE( recorded.Succeeded() );
    CHECK( recorded.Recorded == 1 );
    CHECK( workspace.ReadFile( "case.approved.json" ) == output );

    const auto again = VerifyGoldenMaster(
        cases, [&]( int ) { return output; }, options );
    CHECK( again.Matched == 1 );
}

TEST_CASE( "Golden master case names must differ in more than letter case",
           "[progmasoft][approval][golden-master]" ) {
    const IsolatedFilesystem workspace;
    GoldenMasterOptions options;
    options.Directory = workspace.Root();
    options.Mode = GoldenMasterMode::kRecordMissing;

    const std::vector<GoldenMasterCase<int>> cases{ { "Case", 1 },
                                                    { "case", 2 } };
    const auto result = VerifyGoldenMaster(
        cases, []( int value ) { return std::to_string( value ); }, options );
    CHECK( result.Errors == 1 );
    CHECK( result.Recorded == 1 );
}

TEST_CASE( "An approval extension cannot make received names ambiguous",
           "[progmasoft][approval]" ) {
    const IsolatedFilesystem workspace;
    ApprovalOptions options;
    options.Directory = workspace.Root();
    for ( const char* extension :
          { ".received.txt", ".x.received.txt", ".received" } ) {
        INFO( extension );
        options.Extension = extension;
        const auto result = VerifyApproval( "name", "text", options );
        CHECK( result.Status == ApprovalStatus::kInvalidOptions );
    }
    CHECK( workspace.List().empty() );
}

TEST_CASE( "--approve renames the received file over the approved one",
           "[progmasoft][approval]" ) {
    const IsolatedFilesystem workspace;
    const auto received = workspace.WriteFile( "a.received.txt", "new" );
    workspace.WriteFile( "a.approved.txt", "old" );
    std::error_code error;
    std::filesystem::create_hard_link( received, workspace.Root() / "same", error );
    if ( error ) {
        SKIP( "hard links cannot be made here" );
    }

    const auto result = ApproveReceivedFiles( workspace.Root() );
    REQUIRE( result.Succeeded() );
    CHECK( workspace.ReadFile( "a.approved.txt" ) == "new" );
    CHECK_FALSE( workspace.Exists( "a.received.txt" ) );
    // The same file under its new name, never a half-written copy.
    CHECK( std::filesystem::equivalent( workspace.Root() / "same",
                                        workspace.Root() / "a.approved.txt" ) );
}

TEST_CASE( "--approve fails when a directory cannot be scanned",
           "[progmasoft][approval]" ) {
    const IsolatedFilesystem workspace;
    workspace.WriteFile( "locked/hidden.received.txt", "hidden" );
    workspace.WriteFile( "open/seen.received.txt", "seen" );
    const auto locked = workspace.Root() / "locked";
    std::filesystem::permissions( locked, std::filesystem::perms::none );
    std::error_code error;
    const std::filesystem::directory_iterator probe( locked, error );
    if ( !error ) {
        std::filesystem::permissions( locked,
                                      std::filesystem::perms::owner_all );
        SKIP( "permissions do not keep this user out" );
    }

    const auto result = ApproveReceivedFiles( workspace.Root() );
    std::filesystem::permissions( locked, std::filesystem::perms::owner_all );
    CHECK_FALSE( result.Succeeded() );
    CHECK( result.Promoted.size() == 1 );
    CHECK( workspace.Exists( "open/seen.approved.txt" ) );
}

TEST_CASE( "--approve takes no test specs", "[progmasoft][approval]" ) {
    // `--approve DIR` would promote the files below the current directory.
    CHECK_FALSE( Cli::ParseOptions( { "--approve", "tests/approvals" } ) );
    CHECK_FALSE( Cli::ParseOptions( { "[tag]", "--approve=dir" } ) );
}
