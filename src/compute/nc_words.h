#pragma once

#include "nc_plan.h"
#include <array>
#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace pf::compute
{
// Ordered G/M words and last finite scalar by key, even for a rejected block.
struct NcWords
{
    std::array<std::optional<double>, 26> scalars{};
    std::vector<int> g, m;
    bool invalid = false;

    std::optional<double> word(char key) const noexcept;
    std::size_t scalarCount() const noexcept;
    bool hasG(int command) const noexcept;
    bool hasM(int command) const noexcept;
    bool motion() const noexcept;
    bool toolChange(Controller controller) const noexcept;
};

// This phase accepts an ASCII, uppercase block after comment/header/DIAMON handling.
// It checks the original generated subset, not all controller syntax. Sequence N
// checks (including advancing a valid N in an invalid block) remain with the caller.
NcWords parseNcWords(std::string_view block, Controller controller);
bool ncInteger(double value) noexcept;
} // namespace pf::compute
