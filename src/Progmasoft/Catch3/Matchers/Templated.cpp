// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Matchers/Templated.hpp>

namespace Catch::Matchers
{
    std::string
    MatcherGenericBase::describe() const
    {
        return "Undescribed generic matcher";
    }
} // namespace Catch::Matchers
