// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Matchers/Exception.hpp>

namespace Catch::Matchers
{
    bool
    ExceptionMessageMatcher::match(std::exception const &thrown) const
    {
        return expected_ == thrown.what();
    }

    std::string
    ExceptionMessageMatcher::describe() const
    {
        return "exception message matches \"" + expected_ + '"';
    }

    ExceptionMessageMatcher
    Message(std::string const &message)
    {
        return ExceptionMessageMatcher(message);
    }
} // namespace Catch::Matchers
