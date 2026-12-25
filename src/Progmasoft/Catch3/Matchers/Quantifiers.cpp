// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Matchers/Quantifiers.hpp>

namespace Catch::Matchers
{
    std::string
    AllTrueMatcher::describe() const
    {
        return "contains only true";
    }

    std::string
    NoneTrueMatcher::describe() const
    {
        return "contains no true";
    }

    std::string
    AnyTrueMatcher::describe() const
    {
        return "contains at least one true";
    }
} // namespace Catch::Matchers
