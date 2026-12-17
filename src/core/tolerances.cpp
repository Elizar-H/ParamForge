#include "tolerances.h"
#include "compute/tolerance_math.h"
#include "engine.h"
#include "tooling.h"
#include "turning_profile.h"
#include <QRegularExpression>
#include <algorithm>
#include <initializer_list>
#include <cmath>
#include <stdexcept>

namespace pf
{
double toleranceWidth(double nominal, int grade)
{
    return compute::toleranceWidth(nominal, grade);
}
std::pair<double, double> deviations(const Dimension& d, double nominal, const QString& designation)
{
    if (designation == "m" && (d.key == "bodyDiameter" || d.key == "flangeWidth"))
        return compute::mediumDeviations(nominal);
    static const QRegularExpression pattern("^(H|h|JS|js|IT)([6-9]|1[0-6])$");
    const auto match = pattern.match(designation);
    if (!match.hasMatch() || !d.positions.contains(match.captured(1)))
        throw std::invalid_argument("Недопустимое обозначение допуска для выбранного размера.");
    using Position = compute::TolerancePosition;
    const auto symbol = match.captured(1);
    const auto position = symbol == "H" ? Position::Hole
                          : symbol == "h" ? Position::Shaft
                          : symbol == "JS" ? Position::SymmetricHole
                          : symbol == "js" ? Position::SymmetricShaft
                                           : Position::Standard;
    return compute::standardDeviations(nominal, position, match.captured(2).toInt());
}
Parameters resolveTolerances(Parameters p)
{
    for (const auto& d : dimensions())
    {
        if (!p.json().value(d.designation).isString())
            throw std::invalid_argument("Обозначение допуска должно быть строкой.");
        if (p.s(d.designation).isEmpty())
            continue;
        const auto [lower, upper] = deviations(d, p.n(d.nominal), p.s(d.designation));
        p.set(d.lower, lower);
        p.set(d.upper, upper);
        if (p.s(d.designation) == "m")
            p.set(d.designation, "");
    }
    return p;
}
Parameters setTolerance(Parameters p, const QString& key, const QString& designation)
{
    p.set(dimension(key).designation, designation);
    return resolveStock(p);
}
double minimumStockDiameter(const Parameters& parameters)
{
    const auto p = resolveTolerances(parameters);
    return roundedDimensionSum({target(p.n("flangeDiameter"), p.n("flangeLowerDeviation"), p.n("flangeUpperDeviation")),
                                p.n("finishAllowance"), p.n("finishAllowance"), .1});
}
std::pair<double, double> boreLimits(const Parameters& parameters)
{
    const auto p = resolveTolerances(parameters);
    const auto minimum = dimensionTicks(boringTool(p).minBore) + 2 * dimensionTicks(p.n("clearanceX"));
    const auto maximum =
        dimensionTicks(target(p.n("boreDiameter"), p.n("boreLowerDeviation"), p.n("boreUpperDeviation"))) -
        2 * dimensionTicks(p.n("finishAllowance")) - dimensionTicks(.1);
    return {static_cast<double>(minimum) / 10000, static_cast<double>(maximum) / 10000};
}
Parameters resolveStock(Parameters p)
{
    if (hasProfile(p))
        return resolveProfile(p);
    p = resolveTolerances(p);
    bool axialValid = true;
    for (const auto& key : {"length", "lengthLowerDeviation", "lengthUpperDeviation", "trimAllowance", "cutoffWidth",
                            "frontFacingAllowance", "gripLength", "chuckClearance", "blankLength", "blankOverhang"})
        axialValid &= std::isfinite(p.n(key)) && std::abs(p.n(key)) <= 10000;
    if (axialValid)
    {
        const auto c = calculate(p);
        p.set("blankLength", c.rawStockLength);
        p.set("blankOverhang", c.stockOverhang);
    }
    if (!p.b("autoStockDiameter") && !p.b("autoStockBore"))
        return p;
    const auto usable = [&](std::initializer_list<const char*> keys)
    {
        return std::all_of(keys.begin(), keys.end(), [&](const char* key)
        {
            return std::isfinite(p.n(key)) && std::abs(p.n(key)) <= 10000;
        });
    };
    if (p.b("autoStockDiameter") && usable({"flangeDiameter", "flangeLowerDeviation", "flangeUpperDeviation", "finishAllowance"}))
        p.set("stockDiameter", std::ceil(std::max(p.n("flangeDiameter") + 4, minimumStockDiameter(p))));
    if (p.b("autoStockBore") && usable({"boreDiameter", "boreLowerDeviation", "boreUpperDeviation", "finishAllowance", "clearanceX"}))
    {
        const auto [minimum, maximum] = boreLimits(p);
        p.set("stockBore", std::max(minimum, std::floor(std::min(p.n("boreDiameter") - 2, maximum))));
    }
    return p;
}
} // namespace pf
