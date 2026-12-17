#include "nc_words.h"
#include <algorithm>
#include <bitset>
#include <charconv>
#include <cmath>
#include <system_error>

namespace pf::compute
{
namespace
{
constexpr std::array sinumerikG{710, 18, 90, 94, 95, 97, 40, 54, 0, 1};
constexpr std::array axiomaG{21, 18, 10, 90, 94, 95, 97, 40, 43, 49, 80, 54, 0, 1};
constexpr std::array sinumerikM{3, 5, 8, 9, 30};
// The AxiOMA generated subset uses manual M66, not a machine-builder M6 cycle.
constexpr std::array axiomaM{3, 5, 8, 9, 30, 66};
constexpr std::string_view scalarKeys = "NXZFSTD";

bool asciiUpper(char value) noexcept
{
    return value >= 'A' && value <= 'Z';
}
bool asciiDigit(char value) noexcept
{
    return value >= '0' && value <= '9';
}
bool asciiBlockSpace(char value) noexcept
{
    return value == ' ' || value == '\t';
}
template<class Range>
bool contains(const Range& values, int needle) noexcept
{
    return std::ranges::find(values, needle) != values.end();
}
std::optional<double> decimal(std::string_view token) noexcept
{
    // from_chars has the required locale-independent decimal conversion; unlike
    // the word grammar it doesn't consume a leading plus.
    if (token.front() == '+')
        token.remove_prefix(1);
    double value = 0.;
    const auto* end = token.data() + token.size();
    const auto converted = std::from_chars(token.data(), end, value, std::chars_format::fixed);
    if (converted.ec != std::errc{} || converted.ptr != end || !std::isfinite(value))
        return std::nullopt;
    return value;
}
} // namespace

std::optional<double> NcWords::word(char key) const noexcept
{
    return asciiUpper(key) ? scalars[static_cast<std::size_t>(key - 'A')] : std::nullopt;
}
std::size_t NcWords::scalarCount() const noexcept
{
    return static_cast<std::size_t>(std::ranges::count_if(scalars, [](const auto& value) { return value.has_value(); }));
}
bool NcWords::hasG(int command) const noexcept
{
    return contains(g, command);
}
bool NcWords::hasM(int command) const noexcept
{
    return contains(m, command);
}
bool NcWords::motion() const noexcept
{
    return hasG(0) || hasG(1);
}
bool NcWords::toolChange(Controller controller) const noexcept
{
    return controller == Controller::Sinumerik840Dsl ? word('T').has_value() || word('D').has_value() : hasM(66);
}
bool ncInteger(double value) noexcept
{
    // This preserves the verifier's signed bound, including rejection of INT_MIN.
    return std::isfinite(value) && value == std::floor(value) && std::abs(value) <= 2147483647.;
}

NcWords parseNcWords(std::string_view block, Controller controller)
{
    NcWords out;
    const bool siemens = controller == Controller::Sinumerik840Dsl;
    out.invalid = !siemens && controller != Controller::AxiomaControl;
    // Unsupported commands already make the block invalid. Only supported commands
    // need duplicate bookkeeping instead of scanning an unbounded rejected list.
    std::bitset<711> seenG;
    std::bitset<67> seenM;
    bool anyToken = false;
    for (std::size_t cursor = 0; cursor < block.size();)
    {
        const char key = block[cursor];
        if (!asciiUpper(key))
        {
            out.invalid |= !asciiBlockSpace(key);
            ++cursor;
            continue;
        }

        const auto start = cursor + 1;
        auto end = start;
        if (end < block.size() && (block[end] == '+' || block[end] == '-'))
            ++end;
        const auto wholeStart = end;
        while (end < block.size() && asciiDigit(block[end]))
            ++end;
        bool hasDigit = end != wholeStart;
        if (end < block.size() && block[end] == '.')
        {
            const auto fractionStart = ++end;
            while (end < block.size() && asciiDigit(block[end]))
                ++end;
            hasDigit |= end != fractionStart;
        }
        if (!hasDigit)
        {
            // Keep scanning after junk, as globalMatch did, so a later
            // correctly formed N still reaches the sequence state.
            out.invalid = true;
            ++cursor;
            continue;
        }

        if (!anyToken)
            out.invalid |= key != 'N';
        anyToken = true;
        cursor = end;
        const auto number = decimal(block.substr(start, end - start));
        if (!number.has_value())
        {
            out.invalid = true;
            continue;
        }
        if (key == 'G' || key == 'M')
        {
            if (!ncInteger(*number))
            {
                out.invalid = true;
                continue;
            }
            const auto command = static_cast<int>(*number);
            if (key == 'G')
            {
                const bool allowed = siemens ? contains(sinumerikG, command) : contains(axiomaG, command);
                if (allowed)
                {
                    const auto index = static_cast<std::size_t>(command);
                    out.invalid |= seenG.test(index);
                    seenG.set(index);
                }
                else
                    out.invalid = true;
                out.g.push_back(command);
            }
            else
            {
                const bool allowed = siemens ? contains(sinumerikM, command) : contains(axiomaM, command);
                if (allowed)
                {
                    const auto index = static_cast<std::size_t>(command);
                    out.invalid |= seenM.test(index);
                    seenM.set(index);
                }
                else
                    out.invalid = true;
                out.m.push_back(command);
            }
        }
        else if (scalarKeys.find(key) != std::string_view::npos)
        {
            auto& current = out.scalars[static_cast<std::size_t>(key - 'A')];
            out.invalid |= current.has_value();
            current = *number;
        }
        else
            out.invalid = true;
    }

    const auto moving = out.motion();
    const auto spindleFeedGroup = int(out.hasG(94)) + int(out.hasG(95)) + int(out.hasG(97));
    out.invalid |= !anyToken || (siemens && spindleFeedGroup > 1) ||
                   (out.hasG(0) && out.hasG(1)) || (out.hasG(80) && moving) ||
                   (out.hasG(94) && out.hasG(95)) || (out.hasG(43) && out.hasG(49)) || out.m.size() > 1;
    if ((out.hasM(8) || out.hasM(9)) && (!out.g.empty() || out.scalarCount() != 1))
        out.invalid = true;
    if (moving && (out.toolChange(controller) || out.hasM(30)))
        out.invalid = true;
    return out;
}
} // namespace pf::compute
