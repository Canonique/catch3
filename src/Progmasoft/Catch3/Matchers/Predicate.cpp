// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Matchers/Predicate.hpp>

namespace Catch::Matchers::Detail
{
    std::string
    finalizeDescription(std::string const &desc)
    {
        if (desc.empty())
        {
            return "matches undescribed predicate";
        }
        return "matches predicate: \"" + desc + '"';
    }
} // namespace Catch::Matchers::Detail
