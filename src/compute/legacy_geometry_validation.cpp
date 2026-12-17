#include "legacy_geometry_validation.h"

namespace pf::compute
{
namespace
{
using Reason = SleeveGeometryReason;
using Field = SleeveGeometryField;
constexpr double eps = 1.e-8;

double lo(const SleeveDimension& dimension)
{
    return dimension.nominal + dimension.lowerDeviation;
}
double hi(const SleeveDimension& dimension)
{
    return dimension.nominal + dimension.upperDeviation;
}
} // namespace

std::vector<SleeveGeometryIssue> sleeveNominalGeometryIssues(const SleeveStockInput& part)
{
    std::vector<SleeveGeometryIssue> issues;
    const double length = part.length.nominal, width = part.flangeWidth.nominal, depth = part.counterboreDepth.nominal;
    const double flange = part.flangeDiameter.nominal, body = part.bodyDiameter.nominal;
    const double bore = part.boreDiameter.nominal, counterbore = part.counterboreDiameter.nominal;

    if (width >= length)
        issues.push_back({Reason::FlangeNotShorterThanPart, Field::FlangeWidth});
    if (depth >= length)
        issues.push_back({Reason::CounterboreNotShallowerThanPart, Field::CounterboreDepth});
    if (body >= flange)
        issues.push_back({Reason::BodyNotSmallerThanFlange, Field::BodyDiameter});
    if (bore >= counterbore)
        issues.push_back({Reason::BoreNotSmallerThanCounterbore, Field::CounterboreDiameter});
    if (bore >= body)
        issues.push_back({Reason::BoreNotSmallerThanBody, Field::BoreDiameter});
    if (counterbore >= flange)
        issues.push_back({Reason::CounterboreNotSmallerThanFlange, Field::CounterboreDiameter});
    if (depth >= width && counterbore >= body)
        issues.push_back({Reason::CounterboreNotSmallerThanBodyPastFlange, Field::CounterboreDiameter});
    return issues;
}

std::vector<SleeveGeometryIssue> sleeveToleranceGeometryIssues(const SleeveStockInput& part)
{
    std::vector<SleeveGeometryIssue> issues;
    const double lengthMin = lo(part.length), widthMin = lo(part.flangeWidth), widthMax = hi(part.flangeWidth);
    const double depthMax = hi(part.counterboreDepth), flangeMin = lo(part.flangeDiameter);
    const double bodyMin = lo(part.bodyDiameter), bodyMax = hi(part.bodyDiameter), boreMax = hi(part.boreDiameter);
    const double cbMin = lo(part.counterboreDiameter), cbMax = hi(part.counterboreDiameter);

    if (widthMax >= lengthMin)
        issues.push_back({Reason::TolerancedFlangeNotShorterThanPart, Field::FlangeWidth});
    if (depthMax >= lengthMin)
        issues.push_back({Reason::TolerancedCounterboreNotShallowerThanPart, Field::CounterboreDepth});
    if (bodyMax >= flangeMin)
        issues.push_back({Reason::TolerancedBodyNotSmallerThanFlange, Field::BodyDiameter});
    if (boreMax >= cbMin)
        issues.push_back({Reason::TolerancedBoreNotSmallerThanCounterbore, Field::CounterboreDiameter});
    if ((bodyMin - boreMax) / 2 < 3 - eps)
        issues.push_back({Reason::BodyWallBelowMinimum, Field::BoreDiameter});
    if ((flangeMin - cbMax) / 2 < 3 - eps)
        issues.push_back({Reason::FlangeWallBelowMinimum, Field::CounterboreDiameter});
    if (depthMax >= widthMin - eps && (bodyMin - cbMax) / 2 < 3 - eps)
        issues.push_back({Reason::BodyCounterboreWallBelowMinimum, Field::CounterboreDiameter});
    return issues;
}

std::vector<SleeveGeometryIssue> sleeveFinishingGeometryIssues(const SleeveStockInput& part, double secondClampEnd)
{
    std::vector<SleeveGeometryIssue> issues;
    const double flangeMin = lo(part.flangeDiameter), bodyMax = hi(part.bodyDiameter);
    const double cbMin = lo(part.counterboreDiameter), boreMax = hi(part.boreDiameter);
    const double lengthMin = lo(part.length), widthMin = lo(part.flangeWidth), widthMax = hi(part.flangeWidth);

    if ((flangeMin - bodyMax) / 2 - .5 < .001 - eps)
        issues.push_back({Reason::OutsideShoulderLacksFlat, Field::BodyDiameter});
    if ((cbMin - boreMax) / 2 - .5 < .001 - eps)
        issues.push_back({Reason::InsideShoulderLacksFlat, Field::CounterboreDiameter});
    if (lengthMin - secondClampEnd < 5 - eps)
        issues.push_back({Reason::SecondSetupTailTooShort, Field::Length});
    if (lengthMin - widthMax - .5 < .001 - eps)
        issues.push_back({Reason::BodyStraightTooShort, Field::FlangeWidth});
    if (widthMin - .5 < .001 - eps)
        issues.push_back({Reason::FlangeWidthTooSmallForFillet, Field::FlangeWidth});
    if (lo(part.counterboreDepth) - .5 < .001 - eps)
        issues.push_back({Reason::CounterboreTooShallowForFillet, Field::CounterboreDepth});
    return issues;
}

bool sleeveDrawableGeometry(const SleeveStockInput& part)
{
    // Preserve the diameter-space drawing threshold and its strict depth cutoff;
    // neither is numerically interchangeable with the manufacturing wall rule.
    return hi(part.flangeWidth) < lo(part.length) && hi(part.counterboreDepth) < lo(part.length) &&
           hi(part.bodyDiameter) < lo(part.flangeDiameter) && hi(part.boreDiameter) < lo(part.counterboreDiameter) &&
           lo(part.bodyDiameter) - hi(part.boreDiameter) >= 6 - eps &&
           lo(part.flangeDiameter) - hi(part.counterboreDiameter) >= 6 - eps &&
           (hi(part.counterboreDepth) < lo(part.flangeWidth) ||
            lo(part.bodyDiameter) - hi(part.counterboreDiameter) >= 6 - eps) &&
           lo(part.flangeWidth) > .5 && lo(part.counterboreDepth) > .5;
}
} // namespace pf::compute
