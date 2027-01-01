// Copyright (c) 2027 Canonique.
// SPDX-License-Identifier: LGPL-3.0-or-later
#pragma once

/// The --bench options, for the runner's table of options.

#include <string>
#include <string_view>
#include <vector>

#include "../../Progmasoft/Runner/Expected.hpp"
#include "../../Progmasoft/Runner/Options.hpp"

namespace Canonique::Catch3::Runner
{
    /// One --bench option. Each may be given once.
    struct BenchFlag final
    {
        std::string_view name;
        /// Empty for an option that takes no value.
        std::string_view valueName;
        std::string_view help;
        Progmasoft::Catch3::Runner::Status (*apply)(
            Progmasoft::Catch3::Runner::Options &options,
            const std::string &value);
    };

    [[nodiscard]] const std::vector<BenchFlag> &
    BenchFlags();
} // namespace Canonique::Catch3::Runner
