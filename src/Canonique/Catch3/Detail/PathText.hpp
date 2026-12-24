// Copyright (c) 2026 Progmasoft.
// SPDX-FileCopyrightText: 2026 Canonique <contact@canonique.co>
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

#include <filesystem>
#include <string>

namespace Canonique::Catch3::Detail
{
    /// The path as UTF-8, for messages. Unlike `path::string()` it cannot
    /// fail on a Windows name outside the active code page.
    [[nodiscard]] inline std::string
    PathText(const std::filesystem::path &path)
    {
        // std::u8string from C++20 on, std::string before it.
        const auto text = path.u8string();
        return std::string(text.begin(), text.end());
    }
} // namespace Canonique::Catch3::Detail
