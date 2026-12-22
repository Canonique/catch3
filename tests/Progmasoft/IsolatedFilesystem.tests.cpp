// Copyright (c) 2026 Progmasoft.
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Progmasoft/Catch3.hpp>

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using Progmasoft::Catch3::IsolatedFilesystem;

TEST_CASE("IsolatedFilesystem creates and removes its root automatically",
          "[progmasoft][filesystem]")
{
    std::filesystem::path createdRoot;
    {
        const IsolatedFilesystem fs;
        createdRoot = fs.Root();
        REQUIRE_FALSE(createdRoot.empty());
        CHECK(std::filesystem::is_directory(createdRoot));
        fs.WriteFile("hello.txt", "world");
        CHECK(fs.Exists("hello.txt"));
    }
    CHECK_FALSE(std::filesystem::exists(createdRoot));
}

TEST_CASE("IsolatedFilesystem writes, appends, reads text and binary files",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem fs;
    const auto nested = fs.WriteFile("a/b/note.txt", "line1\r\n");
    CHECK(nested == fs.Path("a/b/note.txt"));
    CHECK(fs.IsDirectory("a/b"));
    CHECK(fs.IsFile("a/b/note.txt"));
    CHECK(fs.ReadFile("a/b/note.txt") == "line1\r\n");

    fs.AppendFile("a/b/note.txt", "line2\n");
    CHECK(fs.ReadFile("a/b/note.txt") == "line1\r\nline2\n");
    CHECK(fs.FileSize("a/b/note.txt") == 13);

    const std::vector<std::uint8_t> payload{ 0x00, 0x01, 0x7F, 0x80, 0xFF };
    fs.WriteBytes("bin/data.bin", payload);
    CHECK(fs.ReadBytes("bin/data.bin") == payload);
    CHECK(fs.FileSize("bin/data.bin") == payload.size());

    fs.WriteBytes("bin/empty.bin", {});
    CHECK(fs.ReadBytes("bin/empty.bin").empty());
    CHECK(fs.FileSize("bin/empty.bin") == 0);
}

TEST_CASE("IsolatedFilesystem lists and removes entries deterministically",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem fs;
    fs.WriteFile("z.txt", "z");
    fs.WriteFile("a/two.txt", "2");
    fs.WriteFile("a/one.txt", "1");
    fs.CreateDirectory("empty");

    CHECK(fs.List()
          == std::vector<std::filesystem::path>{
              "a", "empty", "z.txt" });
    CHECK(fs.List("a")
          == std::vector<std::filesystem::path>{
              std::filesystem::path("a") / "one.txt",
              std::filesystem::path("a") / "two.txt" });
    CHECK(fs.ListRecursive()
          == std::vector<std::filesystem::path>{
              "a",
              std::filesystem::path("a") / "one.txt",
              std::filesystem::path("a") / "two.txt",
              "empty",
              "z.txt" });

    CHECK(fs.Remove("a"));
    CHECK_FALSE(fs.Exists("a"));
    CHECK_FALSE(fs.Remove("a"));
    CHECK_THROWS_AS(fs.Remove("."), std::invalid_argument);
    CHECK_THROWS_AS(fs.Remove(""), std::invalid_argument);
}

TEST_CASE("IsolatedFilesystem rejects escaping and invalid paths",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem fs;
    CHECK_THROWS_AS(fs.Path(".."), std::invalid_argument);
    CHECK_THROWS_AS(fs.Path("../outside.txt"), std::invalid_argument);
    CHECK_THROWS_AS(fs.Path("a/../../outside.txt"), std::invalid_argument);
    CHECK_THROWS_AS(fs.Path(fs.Root()), std::invalid_argument);
    CHECK_THROWS_AS(fs.WriteFile(".", "x"), std::invalid_argument);
    CHECK_THROWS_AS(fs.WriteFile("", "x"), std::invalid_argument);

    // Normalized paths that remain inside the root are accepted.
    CHECK(fs.Path("a/b/../c.txt") == fs.Root() / "a" / "c.txt");

    // Prefix validation rejects separators and traversal.
    CHECK_THROWS_AS(IsolatedFilesystem(""), std::invalid_argument);
    CHECK_THROWS_AS(IsolatedFilesystem(".."), std::invalid_argument);
    CHECK_THROWS_AS(IsolatedFilesystem("bad/prefix"), std::invalid_argument);
}

#if !defined(_WIN32)
TEST_CASE("IsolatedFilesystem blocks symlink escapes outside the root",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem outside;
    outside.WriteFile("secret.txt", "nope");

    const IsolatedFilesystem sandbox;
    std::error_code error;
    std::filesystem::create_directory_symlink(outside.Root(),
                                              sandbox.Root() / "escape",
                                              error);
    if (error)
    {
        SKIP("symbolic links cannot be created in this environment");
    }

    CHECK_THROWS_AS(sandbox.Path("escape/secret.txt"), std::invalid_argument);
    CHECK_THROWS_AS(sandbox.ReadFile("escape/secret.txt"),
                    std::invalid_argument);
}
#endif

TEST_CASE("IsolatedFilesystem copies external trees and cleans read-only files",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem source;
    source.WriteFile("sub/file.txt", "original");

    std::filesystem::path targetRoot;
    {
        const IsolatedFilesystem target;
        targetRoot = target.Root();
        target.CopyIn(source.Root() / "sub", "copied");
        CHECK(target.ReadFile("copied/file.txt") == "original");

        // Make the copied file read-only to confirm cleanup still removes it.
        std::error_code error;
        std::filesystem::permissions(
            target.Path("copied/file.txt"),
            std::filesystem::perms::owner_write
                | std::filesystem::perms::group_write
                | std::filesystem::perms::others_write,
            std::filesystem::perm_options::remove,
            error);
    }
    CHECK_FALSE(std::filesystem::exists(targetRoot));
    CHECK(source.ReadFile("sub/file.txt") == "original");
}

TEST_CASE("IsolatedFilesystem supports Under, Keep and move semantics",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem parent;
    std::filesystem::path keptPath;
    {
        auto child = IsolatedFilesystem::Under(parent.Root(), "child-");
        child.WriteFile("marker.txt", "kept");
        child.Keep();
        CHECK(child.Kept());

        IsolatedFilesystem moved(std::move(child));
        keptPath = moved.Root();
        CHECK(moved.Kept());
        CHECK(moved.ReadFile("marker.txt") == "kept");
        // NOLINTNEXTLINE(bugprone-use-after-move): verifying moved-from state
        CHECK(child.Root().empty());
        // NOLINTNEXTLINE(bugprone-use-after-move): verifying moved-from state
        CHECK_THROWS_AS(child.Path("marker.txt"), std::logic_error);
    }
    CHECK(std::filesystem::is_directory(keptPath));
    CHECK(std::filesystem::is_regular_file(keptPath / "marker.txt"));
}

TEST_CASE("WorkingDirectoryScope enters and restores the working directory",
          "[progmasoft][filesystem]")
{
    const auto original = std::filesystem::current_path();
    const IsolatedFilesystem fs;
    fs.CreateDirectory("work");
    {
        const IsolatedFilesystem::WorkingDirectoryScope scope(fs, "work");
        CHECK(scope.Previous() == original);
        CHECK(std::filesystem::weakly_canonical(std::filesystem::current_path())
              == std::filesystem::weakly_canonical(fs.Path("work")));
    }
    CHECK(std::filesystem::current_path() == original);
}
