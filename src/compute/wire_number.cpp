#include "wire_number.h"

#include <array>
#include <bit>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <system_error>

namespace pf::compute
{
namespace
{
static_assert(std::numeric_limits<double>::is_iec559 && std::numeric_limits<double>::radix == 2 &&
             std::numeric_limits<double>::digits == 53);

bool isDecimalMidpoint(double magnitude, int decimals)
{
    if (magnitude == 0.)
        return false;
    int exponent = 0;
    const double fraction = std::frexp(magnitude, &exponent);
    constexpr int bits = std::numeric_limits<double>::digits;
    const auto significand = static_cast<std::uint64_t>(std::ldexp(fraction, bits));
    // Multiplying by 10^decimals adds decimals factors of two. A half-integer
    // has exactly one factor of two left in its reduced denominator.
    return exponent - bits + std::countr_zero(significand) == -decimals - 1;
}

void incrementLastDigit(std::string& out)
{
    for (auto it = out.rbegin(); it != out.rend(); ++it)
    {
        if (*it == '.')
            continue;
        if (*it != '9')
        {
            ++*it;
            return;
        }
        *it = '0';
    }
    out.insert(out.begin(), '1');
}
} // namespace

std::string fixedNumber(double value, int decimals)
{
    if (decimals < 0 || decimals > MaxWireDecimals)
        throw std::invalid_argument("Unsupported fixed decimal precision.");
    if (std::isnan(value))
        return "nan";
    if (std::isinf(value))
        return value < 0. ? "-inf" : "inf";

    const double magnitude = std::abs(value);
    const bool midpoint = isDecimalMidpoint(magnitude, decimals);
    // One extra place preserves the last '5' exactly at a midpoint. Nudging a
    // floating value with nextafter would not work when an ULP spans a decimal unit.
    constexpr auto bufferSize = std::numeric_limits<double>::max_exponent10 + 1 + 1 + MaxWireDecimals + 1;
    std::array<char, bufferSize> buffer;
    const auto converted = std::to_chars(buffer.data(), buffer.data() + buffer.size(), magnitude,
                                         std::chars_format::fixed, decimals + (midpoint ? 1 : 0));
    if (converted.ec != std::errc{})
        throw std::runtime_error("Failed to format a fixed decimal.");
    std::string out(buffer.data(), converted.ptr);
    if (midpoint)
    {
        out.pop_back(); // exact final '5'
        if (decimals == 0)
            out.pop_back(); // decimal point
        incrementLastDigit(out);
    }
    if (value < 0.)
        out.insert(out.begin(), '-');
    return out;
}

std::string number(double value, int decimals)
{
    auto out = fixedNumber(value, decimals);
    if (out.find('.') != std::string::npos)
    {
        while (out.back() == '0')
            out.pop_back();
        if (out.back() == '.')
            out.pop_back();
    }
    if (out == "-0")
        return "0";
    return out;
}
} // namespace pf::compute
