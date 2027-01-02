// Copyright (c) 2026 Progmasoft.
// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <algorithm>
#include <array>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "tools/Amalgamation.hpp"
#include "tools/Checks.hpp"

namespace Progmasoft::Catch3::Tools
{
    namespace
    {
        namespace fs = std::filesystem;

        constexpr std::string_view kCatch2License = R"(
//              Copyright Catch2 Authors
// Distributed under the Boost Software License, Version 1.0.
//   (See accompanying file LICENSE.txt or copy at
//        https://www.boost.org/LICENSE_1_0.txt)

// SPDX-License-Identifier: BSL-1.0
)";

        // The copyright lines of Progmasoft's and Canonique's files; their
        // license line follows them.
        constexpr std::array<std::string_view, 7> kProgmasoftCopyrights{
            "// Copyright (c) 2026 Progmasoft.\n",
            "// Copyright (c) 2026 Canonique.\n",
            "// Copyright (c) 2026-2027 Canonique.\n",
            "// Copyright (c) 2027 Canonique.\n",
            "// SPDX-FileCopyrightText: 2026 Canonique "
            "<contact@canonique.co>\n",
            "// SPDX-FileCopyrightText: 2026-2027 Canonique "
            "<contact@canonique.co>\n",
            "// SPDX-FileCopyrightText: 2027 Canonique "
            "<contact@canonique.co>\n",
        };
        constexpr std::string_view kProgmasoftLicense
            = "// SPDX-License-Identifier: LGPL-3.0-or-later\n";

        [[nodiscard]] bool
        HasProgmasoftLicense(std::string_view text)
        {
            bool owned = false;
            for (const auto line : kProgmasoftCopyrights)
            {
                if (StartsWith(text, line))
                {
                    text.remove_prefix(line.size());
                    owned = true;
                }
            }
            return owned && StartsWith(text, kProgmasoftLicense);
        }

        /// The files below src/Progmasoft and src/Canonique.
        [[nodiscard]] std::vector<std::string>
        SourceFiles(const fs::path &root,
                    const std::vector<std::string> &extensions)
        {
            auto files
                = FilesBelow(root, root / "src/Progmasoft", extensions, true);
            for (auto &file :
                 FilesBelow(root, root / "src/Canonique", extensions, true))
            {
                files.push_back(std::move(file));
            }
            return files;
        }

        [[nodiscard]] bool
        IsInternalFolder(std::string_view name)
        {
            return name == "Detail" || name == "Internal";
        }

        class ConvenienceHeaders final
        {
        public:
            ConvenienceHeaders(const fs::path &repository, Problems &found)
                : root(repository)
                , problems(found)
            {
                for (const auto &file : UpstreamFiles(repository, found))
                {
                    if (EndsWith(file, ".hpp"))
                    {
                        headers.insert(file.substr(4));
                    }
                }
                for (const auto &entry : RewrittenFiles(repository, found))
                {
                    if (EndsWith(entry.Path, ".hpp")
                        && StartsWith(entry.Path, "src/"))
                    {
                        headers.insert(entry.Path.substr(4));
                    }
                }
            }

            void
            Walk(const std::string &folder)
            {
                Verify(folder);
                for (const auto &name : Subfolders(folder))
                {
                    if (!IsInternalFolder(name))
                    {
                        Walk(folder + "/" + name);
                    }
                }
            }

        private:
            [[nodiscard]] std::vector<std::string>
            HeadersIn(const std::string &folder) const
            {
                const auto prefix = folder + "/";
                std::vector<std::string> found;
                for (const auto &header : headers)
                {
                    if (StartsWith(header, prefix)
                        && header.find('/', prefix.size()) == std::string::npos)
                    {
                        found.push_back(header);
                    }
                }
                return found;
            }

            [[nodiscard]] std::set<std::string>
            Subfolders(const std::string &folder) const
            {
                const auto prefix = folder + "/";
                std::set<std::string> names;
                for (const auto &header : headers)
                {
                    const auto slash = header.find('/', prefix.size());
                    if (StartsWith(header, prefix)
                        && slash != std::string::npos)
                    {
                        names.insert(header.substr(prefix.size(),
                                                   slash - prefix.size()));
                    }
                }
                return names;
            }

            [[nodiscard]] std::vector<std::string>
            Wanted(const std::string &folder) const
            {
                auto wanted = HeadersIn(folder);
                for (const auto &name : Subfolders(folder))
                {
                    const auto subfolder = folder + "/" + name;
                    if (IsInternalFolder(name))
                    {
                        const auto inner = HeadersIn(subfolder);
                        wanted.insert(wanted.end(), inner.begin(), inner.end());
                    }
                    else
                    {
                        wanted.push_back(subfolder + "/All.hpp");
                    }
                }
                std::sort(wanted.begin(), wanted.end());
                return wanted;
            }

            void
            Verify(const std::string &folder)
            {
                const auto name = folder + "/All.hpp";
                if (headers.count(name) == 0)
                {
                    problems.push_back("missing convenience header: " + name);
                    return;
                }
                std::vector<std::string> includes;
                const auto text = ReadOrReport(root / "src" / name, problems);
                for (const auto &line : SplitLines(text))
                {
                    const auto include = ParseInclude(line);
                    if (StartsWith(line, "#include") && include
                        && include->Angled
                        && StartsWith(include->Name, "Progmasoft/Catch3/")
                        && EndsWith(include->Name, ".hpp"))
                    {
                        includes.push_back(include->Name);
                    }
                }
                if (!std::is_sorted(includes.begin(), includes.end()))
                {
                    problems.push_back(name + ": includes are not sorted");
                }
                std::set<std::string> seen;
                for (const auto &include : includes)
                {
                    if (!seen.insert(include).second)
                    {
                        problems.push_back(name + ": duplicated include "
                                           + include);
                    }
                }
                std::set<std::string> wanted;
                for (auto &include : Wanted(folder))
                {
                    if (include != name)
                    {
                        wanted.insert(std::move(include));
                    }
                }
                for (const auto &include : wanted)
                {
                    if (seen.count(include) == 0
                        && include
                               != "Progmasoft/Catch3/Internal/"
                                  "WindowsHProxy.hpp")
                    {
                        problems.push_back(name + ": missing include "
                                           + include);
                    }
                }
                for (const auto &include : seen)
                {
                    if (wanted.count(include) == 0)
                    {
                        problems.push_back(name + ": superfluous include "
                                           + include);
                    }
                }
            }

            fs::path root;
            Problems &problems;
            std::set<std::string> headers;
        };
    } // namespace

    void
    CheckLicenses(const fs::path &root, Problems &problems)
    {
        const auto upstream = UpstreamFiles(root, problems);
        for (const auto &entry : RewrittenFiles(root, problems))
        {
            if (upstream.count(entry.Path) != 0)
            {
                problems.push_back(entry.Path
                                   + " is listed in both upstreamFiles.txt "
                                     "and rewrittenFiles.txt");
            }
        }
        for (const char *directory : { "src/Progmasoft",
                                       "src/Canonique",
                                       "tests",
                                       "examples",
                                       "fuzzing",
                                       "tools" })
        {
            for (const auto &file :
                 FilesBelow(root, root / directory, { ".cpp", ".hpp" }, true))
            {
                const bool progmasoft
                    = StartsWith(file, "tools/")
                      || file.find("Canonique/") != std::string::npos
                      || (file.find("Progmasoft/") != std::string::npos
                          && upstream.count(file) == 0);
                const auto text = ReadOrReport(root / file, problems);
                if (progmasoft ? !HasProgmasoftLicense(text)
                               : !StartsWith(text, kCatch2License))
                {
                    problems.push_back(file + " does not have its license");
                }
            }
        }
    }

    void
    CheckConvenienceHeaders(const fs::path &root, Problems &problems)
    {
        ConvenienceHeaders{ root, problems }.Walk("Progmasoft/Catch3");
    }

    void
    CheckPragmaOnce(const fs::path &root, Problems &problems)
    {
        for (const auto &file : SourceFiles(root, { ".hpp" }))
        {
            const auto text = ReadOrReport(root / file, problems);
            if (!StartsWith(text, "#pragma once\n")
                && text.find("\n#pragma once\n") == std::string::npos)
            {
                problems.push_back(file + " has no #pragma once");
            }
        }
    }

    void
    CheckDuplicateFilenames(const fs::path &root, Problems &problems)
    {
        std::set<std::string> names;
        for (const auto &file : SourceFiles(root, { ".cpp" }))
        {
            const auto name = fs::path{ file }.filename().string();
            if (!names.insert(name).second)
            {
                problems.push_back(file
                                   + " shares its name with another source");
            }
        }
    }
} // namespace Progmasoft::Catch3::Tools
