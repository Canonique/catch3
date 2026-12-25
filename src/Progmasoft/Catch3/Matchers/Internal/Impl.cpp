// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Interfaces/IRegistryHub.hpp>
#include <Progmasoft/Catch3/Matchers/Internal/Impl.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>

#include <string>
#include <utility>

namespace Catch
{
    void
    handleExceptionMatchExpr(AssertionHandler &handler,
                             StringMatcher const &matcher)
    {
        std::string message = Catch::translateActiveException();
        MatchExpr<std::string, StringMatcher const &> expression(
            std::move(message),
            matcher);
        handler.handleExpr(expression);
    }
} // namespace Catch
