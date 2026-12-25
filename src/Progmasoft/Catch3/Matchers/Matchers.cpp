// Copyright (c) 2026 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later

#include <Progmasoft/Catch3/Interfaces/IRegistryHub.hpp>
#include <Progmasoft/Catch3/Matchers/ContainerProperties.hpp>
#include <Progmasoft/Catch3/Matchers/Exception.hpp>
#include <Progmasoft/Catch3/Matchers/Matchers.hpp>
#include <Progmasoft/Catch3/Matchers/Templated.hpp>
#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Catch
{
    void
    handleExceptionMatchExpr(AssertionHandler &handler,
                             const StringMatcher &matcher)
    {
        handler.handleExpr(
            Matchers::Detail::Judge(translateActiveException(), matcher));
    }
} // namespace Catch

namespace Catch::Matchers
{
    std::string
    MatcherUntypedBase::describe() const
    {
        return "Undescribed matcher";
    }

    std::string
    MatcherGenericBase::describe() const
    {
        return "Undescribed generic matcher";
    }

    namespace Detail
    {
        std::string
        DescribeChain(const std::vector<std::string> &parts,
                      std::string_view word)
        {
            std::string description = "( ";
            for (std::size_t index = 0; index < parts.size(); ++index)
            {
                if (index > 0)
                {
                    description += word;
                }
                description += parts[index];
            }
            description += " )";
            return description;
        }
    } // namespace Detail

    std::string
    IsEmptyMatcher::describe() const
    {
        return "is empty";
    }

    std::string
    HasSizeMatcher::describe() const
    {
        return "has size == " + std::to_string(size_);
    }

    ExceptionMessageMatcher::ExceptionMessageMatcher(std::string message)
        : message_(std::move(message))
    {}

    bool
    ExceptionMessageMatcher::match(const std::exception &exception) const
    {
        return message_ == exception.what();
    }

    std::string
    ExceptionMessageMatcher::describe() const
    {
        return "exception message matches \"" + message_ + '"';
    }

    ExceptionMessageMatcher
    Message(std::string message)
    {
        return ExceptionMessageMatcher{ std::move(message) };
    }
} // namespace Catch::Matchers
