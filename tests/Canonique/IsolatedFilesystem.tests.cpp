// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#include <Canonique/Catch3/IsolatedFilesystem.hpp>
#include <Progmasoft/Catch3.hpp>
#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

using Canonique::Catch3::IsolatedFilesystem;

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
          == std::vector<std::filesystem::path>{ "a", "empty", "z.txt" });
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
        std::filesystem::permissions(target.Path("copied/file.txt"),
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

namespace
{
    /// False where links cannot be made, as for an unprivileged Windows user.
    [[nodiscard]] bool
    MakeLink(const std::filesystem::path &target,
             const std::filesystem::path &link)
    {
        std::error_code error;
        if (std::filesystem::is_directory(target, error))
        {
            std::filesystem::create_directory_symlink(target, link, error);
        }
        else
        {
            std::filesystem::create_symlink(target, link, error);
        }
        return !error;
    }

    [[nodiscard]] bool
    OwnerCanWrite(const std::filesystem::path &path)
    {
        return (std::filesystem::status(path).permissions()
                & std::filesystem::perms::owner_write)
               != std::filesystem::perms::none;
    }

    /// MSVC's library makes a file read-only only when nobody may write it.
    void
    MakeReadOnly(const std::filesystem::path &path)
    {
        std::filesystem::permissions(path,
                                     std::filesystem::perms::owner_write
                                         | std::filesystem::perms::group_write
                                         | std::filesystem::perms::others_write,
                                     std::filesystem::perm_options::remove);
        REQUIRE_FALSE(OwnerCanWrite(path));
    }
} // namespace

TEST_CASE("IsolatedFilesystem cleanup leaves what a link at its root leads to",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem holder;
    const IsolatedFilesystem outside;
    const auto kept = outside.WriteFile("keep.txt", "keep");
    MakeReadOnly(kept);
    std::filesystem::path root;
    {
        const auto sandbox
            = IsolatedFilesystem::Under(holder.Root(), "sandbox-");
        root = sandbox.Root();
        std::filesystem::rename(root, holder.Root() / "moved");
        if (!MakeLink(outside.Root(), root))
        {
            SKIP("symbolic links cannot be created in this environment");
        }
        CHECK_THROWS(sandbox.WriteFile("new.txt", "x"));
    }
    CHECK(outside.ReadFile("keep.txt") == "keep");
    CHECK_FALSE(OwnerCanWrite(kept));
    CHECK_FALSE(outside.Exists("new.txt"));
    // The link took the root's place, so it goes.
    CHECK_FALSE(std::filesystem::exists(std::filesystem::symlink_status(root)));
}

TEST_CASE("IsolatedFilesystem removes nothing through a replaced parent",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem holder;
    const IsolatedFilesystem outside;
    holder.CreateDirectory("base");
    std::filesystem::path victim;
    {
        const auto sandbox
            = IsolatedFilesystem::Under(holder.Root() / "base", "sandbox-");
        const auto name = sandbox.Root().filename();
        victim = outside.WriteFile(name / "keep.txt", "keep");
        std::filesystem::rename(holder.Root() / "base",
                                holder.Root() / "moved");
        if (!MakeLink(outside.Root(), holder.Root() / "base"))
        {
            SKIP("symbolic links cannot be created in this environment");
        }
        CHECK_THROWS(sandbox.ReadFile("keep.txt"));
    }
    CHECK(std::filesystem::is_regular_file(victim));
}

TEST_CASE("IsolatedFilesystem does not write through a dangling link",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem outside;
    const IsolatedFilesystem sandbox;
    std::error_code error;
    std::filesystem::create_symlink(outside.Root() / "new.txt",
                                    sandbox.Root() / "file",
                                    error);
    if (error)
    {
        SKIP("symbolic links cannot be created in this environment");
    }
    std::filesystem::create_directory_symlink(outside.Root() / "directory",
                                              sandbox.Root() / "directory",
                                              error);

    CHECK_THROWS_AS(sandbox.WriteFile("file", "x"), std::invalid_argument);
    CHECK_THROWS_AS(sandbox.AppendFile("file", "x"), std::invalid_argument);
    CHECK_THROWS(sandbox.WriteFile("directory/inner.txt", "x"));
    CHECK(outside.List().empty());

    // The link itself can go.
    CHECK(sandbox.Remove("file"));
    CHECK_FALSE(std::filesystem::exists(
        std::filesystem::symlink_status(sandbox.Root() / "file")));
}

TEST_CASE("IsolatedFilesystem removes a link and not what it leads to",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem outside;
    outside.WriteFile("keep.txt", "keep");
    const IsolatedFilesystem sandbox;
    sandbox.WriteFile("real/keep.txt", "keep");
    if (!MakeLink(sandbox.Root() / "real", sandbox.Root() / "inner")
        || !MakeLink(outside.Root(), sandbox.Root() / "outer"))
    {
        SKIP("symbolic links cannot be created in this environment");
    }

    CHECK(sandbox.Remove("inner/"));
    CHECK(sandbox.ReadFile("real/keep.txt") == "keep");
    CHECK(sandbox.Remove("outer"));
    CHECK(outside.ReadFile("keep.txt") == "keep");
    CHECK(sandbox.List() == std::vector<std::filesystem::path>{ "real" });
}

TEST_CASE("IsolatedFilesystem copies a tree of links to files, as runfiles are",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem outside;
    outside.WriteFile("data.txt", "data");
    const IsolatedFilesystem source;
    source.WriteFile("tree/a.txt", "a");
    if (!MakeLink(outside.Root() / "data.txt",
                  source.Root() / "tree" / "data.txt"))
    {
        SKIP("symbolic links cannot be created in this environment");
    }

    const IsolatedFilesystem sandbox;
    sandbox.CopyIn(source.Root() / "tree", "copy");
    CHECK(sandbox.ReadFile("copy/data.txt") == "data");
    // The copy is a file of its own.
    CHECK_FALSE(
        std::filesystem::is_symlink(sandbox.Root() / "copy" / "data.txt"));
    sandbox.WriteFile("copy/data.txt", "changed");
    CHECK(outside.ReadFile("data.txt") == "data");
}

TEST_CASE("IsolatedFilesystem follows no link to a directory outside the tree",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem outside;
    outside.WriteFile("directory/file.txt", "file");
    const IsolatedFilesystem source;
    source.WriteFile("tree/a.txt", "a");
    if (!MakeLink(outside.Root() / "directory", source.Root() / "tree" / "out"))
    {
        SKIP("symbolic links cannot be created in this environment");
    }

    const IsolatedFilesystem sandbox;
    CHECK_THROWS_AS(sandbox.CopyIn(source.Root() / "tree", "copy"),
                    std::invalid_argument);
    CHECK_FALSE(sandbox.Exists("copy"));

    // Nor one that leads nowhere.
    std::filesystem::remove(source.Root() / "tree" / "out");
    REQUIRE(
        MakeLink(outside.Root() / "missing", source.Root() / "tree" / "out"));
    CHECK_THROWS_AS(sandbox.CopyIn(source.Root() / "tree", "copy"),
                    std::invalid_argument);
    CHECK_FALSE(sandbox.Exists("copy"));
}

TEST_CASE("IsolatedFilesystem follows links that stay inside a copied tree",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem source;
    source.WriteFile("tree/real/a.txt", "a");
    if (!MakeLink(source.Root() / "tree" / "real",
                  source.Root() / "tree" / "alias"))
    {
        SKIP("symbolic links cannot be created in this environment");
    }

    const IsolatedFilesystem sandbox;
    sandbox.CopyIn(source.Root() / "tree", "copy");
    CHECK(sandbox.ReadFile("copy/alias/a.txt") == "a");
    CHECK_FALSE(std::filesystem::is_symlink(sandbox.Root() / "copy" / "alias"));

    // A link back up the tree would be followed without end.
    REQUIRE(MakeLink(source.Root() / "tree",
                     source.Root() / "tree" / "real" / "up"));
    CHECK_THROWS_AS(sandbox.CopyIn(source.Root() / "tree", "again"),
                    std::invalid_argument);
    CHECK_FALSE(sandbox.Exists("again"));
}

TEST_CASE("IsolatedFilesystem does not copy over a link that leads out",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem outside;
    outside.WriteFile("target.txt", "keep");
    const IsolatedFilesystem source;
    source.WriteFile("tree/file.txt", "new");
    const IsolatedFilesystem sandbox;
    sandbox.CreateDirectory("copy");
    if (!MakeLink(outside.Root() / "target.txt",
                  sandbox.Root() / "copy" / "file.txt"))
    {
        SKIP("symbolic links cannot be created in this environment");
    }

    CHECK_THROWS_AS(sandbox.CopyIn(source.Root() / "tree", "copy"),
                    std::invalid_argument);
    CHECK_THROWS_AS(sandbox.CopyIn(source.Root() / "tree" / "file.txt", "copy"),
                    std::invalid_argument);
    CHECK(outside.ReadFile("target.txt") == "keep");
}

TEST_CASE("IsolatedFilesystem refuses copies and reads that cannot work",
          "[progmasoft][filesystem]")
{
    const IsolatedFilesystem sandbox;
    sandbox.WriteFile("tree/a.txt", "a");

    CHECK_THROWS_AS(sandbox.CopyIn(sandbox.Root() / "tree", "tree/copy"),
                    std::invalid_argument);
    CHECK_THROWS_AS(
        sandbox.CopyIn(sandbox.Root() / "tree" / "a.txt", "tree/a.txt"),
        std::invalid_argument);
    CHECK(sandbox.ReadFile("tree/a.txt") == "a");
    CHECK_THROWS_AS(sandbox.ReadFile("tree"), std::runtime_error);
    CHECK_THROWS_AS(sandbox.WriteFile("file/", "x"), std::invalid_argument);

    // A file copied onto a directory goes into it.
    sandbox.WriteFile("b.txt", "b");
    sandbox.CopyIn(sandbox.Root() / "b.txt", "tree");
    CHECK(sandbox.ReadFile("tree/b.txt") == "b");
}
