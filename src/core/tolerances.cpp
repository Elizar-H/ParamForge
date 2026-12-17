#include "tolerances.h"
#include "compute/sleeve_readiness.h"
#include "compute/tolerance_math.h"
#include "sleeve_input_adapter.h"
#include "tooling.h"
#include "turning_profile.h"
#include <QRegularExpression>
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
    return compute::minimumSleeveStockDiameter(sleeve_detail::geometryInput(p).flangeDiameter, p.n("finishAllowance"));
}
std::pair<double, double> boreLimits(const Parameters& parameters)
{
    const auto p = resolveTolerances(parameters);
    return compute::sleeveBoreLimits(sleeve_detail::geometryInput(p).boreDiameter, boringTool(p).minBore,
                                    p.n("clearanceX"), p.n("finishAllowance"));
}
Parameters resolveStock(Parameters p)
{
    if (hasProfile(p))
        return resolveProfile(p);
    p = resolveTolerances(p);
    auto blank = sleeve_detail::stockInput(p);
    if (compute::resolveSleeveAxialBlank(blank))
    {
        p.set("blankLength", blank.blankLength);
        p.set("blankOverhang", blank.blankOverhang);
    }
    const auto finish = p.n("finishAllowance");
    if (p.b("autoStockDiameter") && compute::sleeveAutomaticDiameterUsable(blank, finish))
        p.set("stockDiameter", compute::automaticSleeveStockDiameter(blank.flangeDiameter, finish));
    if (p.b("autoStockBore") && compute::sleeveAutomaticBoreUsable(blank, finish))
        p.set("stockBore", compute::automaticSleeveStockBore(blank.boreDiameter, boringTool(p).minBore,
                                                           blank.clearanceX, finish));
    return p;
}
} // namespace pf
