// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <Progmasoft/Catch3/Message.hpp>
#include <Progmasoft/Catch3/TestMacros.hpp>

#include <Progmasoft/Catch3/Interfaces/IResultCapture.hpp>

#include <Progmasoft/Catch3/Approval.hpp>
#include <Progmasoft/Catch3/ForAll.hpp>
#include <Progmasoft/Catch3/GoldenMaster.hpp>
#include <Progmasoft/Catch3/Property.hpp>
#include <Progmasoft/Catch3/Snapshot.hpp>
#include <Progmasoft/Catch3/Strategy/Context.hpp>

#include <string>

/// Runs a property and reports its replay seed and minimized counterexample.
#define CATCH3_CHECK_PROPERTY( ... )                            \
    do {                                                        \
        const auto catch3PropertyResult =                       \
            ::Progmasoft::Catch3::CheckProperty( __VA_ARGS__ ); \
        INFO( catch3PropertyResult.Describe() );                \
        CHECK( catch3PropertyResult.Succeeded() );              \
    } while ( false )

/// Compares a value with a named snapshot and reports the first difference.
#define CATCH3_CHECK_SNAPSHOT( name, actual, options )                      \
    do {                                                                    \
        const auto catch3SnapshotResult =                                   \
            ::Progmasoft::Catch3::CompareSnapshot( name, actual, options ); \
        INFO( catch3SnapshotResult.Message );                               \
        CHECK( catch3SnapshotResult.Succeeded() );                          \
    } while ( false )

/// As CATCH3_CHECK_SNAPSHOT, but ends the test case on failure.
#define CATCH3_REQUIRE_SNAPSHOT( name, actual, options )                    \
    do {                                                                    \
        const auto catch3SnapshotResult =                                   \
            ::Progmasoft::Catch3::CompareSnapshot( name, actual, options ); \
        INFO( catch3SnapshotResult.Message );                               \
        REQUIRE( catch3SnapshotResult.Succeeded() );                        \
    } while ( false )

/// Compares a JSON payload with a named snapshot by structure.
#define CATCH3_CHECK_JSON_SNAPSHOT( name, actual, options )                     \
    do {                                                                        \
        const auto catch3SnapshotResult =                                       \
            ::Progmasoft::Catch3::CompareJsonSnapshot( name, actual, options ); \
        INFO( catch3SnapshotResult.Message );                                   \
        CHECK( catch3SnapshotResult.Succeeded() );                              \
    } while ( false )

/// As CATCH3_CHECK_JSON_SNAPSHOT, but ends the test case on failure.
#define CATCH3_REQUIRE_JSON_SNAPSHOT( name, actual, options )                   \
    do {                                                                        \
        const auto catch3SnapshotResult =                                       \
            ::Progmasoft::Catch3::CompareJsonSnapshot( name, actual, options ); \
        INFO( catch3SnapshotResult.Message );                                   \
        REQUIRE( catch3SnapshotResult.Succeeded() );                            \
    } while ( false )

/// Compares an XML payload with a named snapshot by structure.
#define CATCH3_CHECK_XML_SNAPSHOT( name, actual, options )                     \
    do {                                                                       \
        const auto catch3SnapshotResult =                                      \
            ::Progmasoft::Catch3::CompareXmlSnapshot( name, actual, options ); \
        INFO( catch3SnapshotResult.Message );                                  \
        CHECK( catch3SnapshotResult.Succeeded() );                             \
    } while ( false )

/// As CATCH3_CHECK_XML_SNAPSHOT, but ends the test case on failure.
#define CATCH3_REQUIRE_XML_SNAPSHOT( name, actual, options )                   \
    do {                                                                       \
        const auto catch3SnapshotResult =                                      \
            ::Progmasoft::Catch3::CompareXmlSnapshot( name, actual, options ); \
        INFO( catch3SnapshotResult.Message );                                  \
        REQUIRE( catch3SnapshotResult.Succeeded() );                           \
    } while ( false )

/// Compares binary data with a named snapshot byte by byte.
#define CATCH3_CHECK_BINARY_SNAPSHOT( name, actual, options )                   \
    do {                                                                        \
        const auto catch3SnapshotResult =                                       \
            ::Progmasoft::Catch3::CompareBinarySnapshot( name,                  \
                                                         actual,                \
                                                         options );             \
        INFO( catch3SnapshotResult.Message );                                   \
        CHECK( catch3SnapshotResult.Succeeded() );                              \
    } while ( false )

/// As CATCH3_CHECK_BINARY_SNAPSHOT, but ends the test case on failure.
#define CATCH3_REQUIRE_BINARY_SNAPSHOT( name, actual, options )                 \
    do {                                                                        \
        const auto catch3SnapshotResult =                                       \
            ::Progmasoft::Catch3::CompareBinarySnapshot( name,                  \
                                                         actual,                \
                                                         options );             \
        INFO( catch3SnapshotResult.Message );                                   \
        REQUIRE( catch3SnapshotResult.Succeeded() );                            \
    } while ( false )

/// Verifies text, JSON, or XML output against its approved baseline and writes
/// a received file beside it on mismatch.
#define CATCH3_CHECK_APPROVAL( name, actual, options )                    \
    do {                                                                  \
        const auto catch3ApprovalResult =                                 \
            ::Progmasoft::Catch3::VerifyApproval( name, actual, options ); \
        INFO( catch3ApprovalResult.Message );                             \
        CHECK( catch3ApprovalResult.Succeeded() );                        \
    } while ( false )

/// As CATCH3_CHECK_APPROVAL, but ends the test case on failure.
#define CATCH3_REQUIRE_APPROVAL( name, actual, options )                  \
    do {                                                                  \
        const auto catch3ApprovalResult =                                 \
            ::Progmasoft::Catch3::VerifyApproval( name, actual, options ); \
        INFO( catch3ApprovalResult.Message );                             \
        REQUIRE( catch3ApprovalResult.Succeeded() );                      \
    } while ( false )

/// Verifies binary output against its approved baseline and writes a received
/// file beside it on mismatch.
#define CATCH3_CHECK_BINARY_APPROVAL( name, actual, options )                   \
    do {                                                                        \
        const auto catch3ApprovalResult =                                       \
            ::Progmasoft::Catch3::VerifyBinaryApproval( name, actual, options ); \
        INFO( catch3ApprovalResult.Message );                                   \
        CHECK( catch3ApprovalResult.Succeeded() );                              \
    } while ( false )

/// As CATCH3_CHECK_BINARY_APPROVAL, but ends the test case on failure.
#define CATCH3_REQUIRE_BINARY_APPROVAL( name, actual, options )                 \
    do {                                                                        \
        const auto catch3ApprovalResult =                                       \
            ::Progmasoft::Catch3::VerifyBinaryApproval( name, actual, options ); \
        INFO( catch3ApprovalResult.Message );                                   \
        REQUIRE( catch3ApprovalResult.Succeeded() );                            \
    } while ( false )

/// Runs a golden master batch and reports any drifted or failing cases.
#define CATCH3_CHECK_GOLDEN_MASTER( cases, producer, options )             \
    do {                                                                   \
        const auto catch3GoldenResult =                                    \
            ::Progmasoft::Catch3::VerifyGoldenMaster( cases,               \
                                                      producer,            \
                                                      options );           \
        INFO( catch3GoldenResult.Describe() );                             \
        CHECK( catch3GoldenResult.Succeeded() );                           \
    } while ( false )

/// As CATCH3_CHECK_GOLDEN_MASTER, but ends the test case on failure.
#define CATCH3_REQUIRE_GOLDEN_MASTER( cases, producer, options )           \
    do {                                                                   \
        const auto catch3GoldenResult =                                    \
            ::Progmasoft::Catch3::VerifyGoldenMaster( cases,               \
                                                      producer,            \
                                                      options );           \
        INFO( catch3GoldenResult.Describe() );                             \
        REQUIRE( catch3GoldenResult.Succeeded() );                         \
    } while ( false )

/// Runs ForAll( [options,] strategy..., body ) under the name of the
/// current test case, which keys the example database, and reports the
/// result through Catch2: the minimized counterexample, its notes and its
/// replay token on failure.
#define CATCH3_CHECK_FOR_ALL( ... )                                          \
    do {                                                                     \
        const ::Progmasoft::Catch3::Detail::PropertyNameScope catch3Name(    \
            ::Catch::getResultCapture().getCurrentTestName() + ":" +         \
            std::to_string( __LINE__ ) );                                    \
        const auto catch3ForAllResult =                                      \
            ::Progmasoft::Catch3::ForAll( __VA_ARGS__ );                     \
        INFO( catch3ForAllResult.Describe() );                               \
        CHECK( catch3ForAllResult.Succeeded() );                             \
    } while ( false )

/// As CATCH3_CHECK_FOR_ALL, but ends the test case on failure.
#define CATCH3_REQUIRE_FOR_ALL( ... )                                        \
    do {                                                                     \
        const ::Progmasoft::Catch3::Detail::PropertyNameScope catch3Name(    \
            ::Catch::getResultCapture().getCurrentTestName() + ":" +         \
            std::to_string( __LINE__ ) );                                    \
        const auto catch3ForAllResult =                                      \
            ::Progmasoft::Catch3::ForAll( __VA_ARGS__ );                     \
        INFO( catch3ForAllResult.Describe() );                               \
        REQUIRE( catch3ForAllResult.Succeeded() );                           \
    } while ( false )
