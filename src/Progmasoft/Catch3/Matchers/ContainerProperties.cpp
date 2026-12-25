// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Matchers/ContainerProperties.hpp>

#include <string>

namespace Catch::Matchers
{
    std::string
    IsEmptyMatcher::describe() const
    {
        return "is empty";
    }

    std::string
    HasSizeMatcher::describe() const
    {
        return "has size == " + std::to_string(expectedSize_);
    }
} // namespace Catch::Matchers
