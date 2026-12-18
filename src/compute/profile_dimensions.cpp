#include "profile_dimensions.h"
#include "axial_metric.h"
#include "numerics.h"
#include <cmath>
#include <initializer_list>
#include <stdexcept>

namespace pf::compute
{
std::optional<std::size_t> closingBoreIndex(const ProfileGeometry& profile)
{
    if (profile.blind)
        return {};
    return detail::findDerivedBoreIndex(profile.inner.size(), profile.firstEndLeft, !profile.derivedBoreId.empty(),
        [&](std::size_t i) { return profile.inner[i].id == profile.derivedBoreId; });
}

std::pair<double, double> profileGradeDeviations(double nominal, ProfileLandChain chain,
                                               ProfileSizeSlot slot, ProfileGrade designation)
{
    using Position = TolerancePosition;
    const auto position = designation.position;
    const bool allowed = slot == ProfileSizeSlot::Length ? position == Position::Standard
                       : chain == ProfileLandChain::Inner ? position == Position::Hole || position == Position::SymmetricHole
                                                          : position == Position::Shaft || position == Position::SymmetricShaft;
    // In the legacy format both the spelling (adapter) and the class/grade are checked
    // before attempting the numerical fit. The fixed-sleeve general m grade is not allowed.
    if (!allowed || designation.grade < 6 || designation.grade > 16)
        throw std::invalid_argument("Недопустимое обозначение допуска для выбранного размера.");
    return standardDeviations(nominal, position, designation.grade);
}

void resolveProfileDimensions(ProfileGeometry& profile, const ProfileGradeLookup& gradeAt, const ProfileSizeSink& onChange)
{
    using Chain = ProfileLandChain;
    using Slot = ProfileSizeSlot;
    const auto closing = closingBoreIndex(profile);
    const auto apply = [&](Chain chain, std::size_t index, Slot slot, SizeSpec& size)
    {
        if (!gradeAt)
            return;
        const auto grade = gradeAt(chain, index, slot);
        if (!grade)
            return;
        const auto [lower, upper] = profileGradeDeviations(size.nominal, chain, slot, *grade);
        size.lower = lower;
        size.upper = upper;
        if (onChange)
            onChange({chain, index, slot, size, ProfileSizeSource::StandardTolerance});
    };
    for (const auto chain : {Chain::Outer, Chain::Inner})
    {
        auto& lands = chain == Chain::Outer ? profile.outer : profile.inner;
        for (std::size_t i = 0; i < lands.size(); ++i)
        {
            auto& land = lands[i];
            apply(chain, i, Slot::Diameter, land.diameter);
            // Even a malformed duplicate closing ID has no independent grade or depth.
            if (chain == Chain::Outer || !closing || land.id != profile.inner[*closing].id)
                apply(chain, i, Slot::Length, land.length);
        }
    }
    if (closing)
    {
        auto& remainder = profile.inner[*closing];
        double length = axialTotal(profile);
        for (const auto& segment : profile.inner)
            if (segment.id != remainder.id)
                length -= segment.length.nominal;
        remainder.length = {roundTo(length), 0, 0};
        if (onChange)
            onChange({Chain::Inner, *closing, Slot::Length, remainder.length, ProfileSizeSource::ClosingBore});
    }
}

bool profileSizeWithinRange(const SizeSpec& size)
{
    if (!std::isfinite(size.nominal) || size.nominal < .001 || size.nominal > 10000 ||
        size.lower > size.upper || size.nominal + size.lower <= 0)
        return false;
    const auto aim = size.aim();
    return std::isfinite(aim) && aim >= size.nominal + size.lower - 1.e-8 &&
           aim <= size.nominal + size.upper + 1.e-8;
}

bool profileSpanHasPositiveLength(std::pair<double, double> span)
{
    // As in the old validation, this guards the computed length; individual raw numbers
    // are checked separately before any machining data is accepted.
    return !(span.second - span.first <= .00001);
}

bool profileTotalWithinRange(double total)
{
    return std::isfinite(total) && total >= .001 && total <= 9900;
}

void visitProfileLandSizeIssues(const ProfileGeometry& profile, ProfileLandChain chain, std::size_t index,
                                const ProfileLandSizeSink& report)
{
    const auto& land = (chain == ProfileLandChain::Outer ? profile.outer : profile.inner).at(index);
    if (!profileSizeWithinRange(land.diameter))
        report(ProfileLandSizeIssue::InvalidDiameter);
    if (!profileSizeWithinRange(land.length))
        report(ProfileLandSizeIssue::InvalidLength);
    if (!profileSpanHasPositiveLength(axialSpan(profile, land.id)))
        report(ProfileLandSizeIssue::NonPositiveSpan);
}

bool editorAllowsNominalProfile(const ProfileGeometry& profile)
{
    for (const auto* lands : {&profile.outer, &profile.inner})
        for (const auto& land : *lands)
            if (land.length.nominal < .001 || land.length.nominal > 10000)
                return false;
    double a = 0;
    for (const auto& od : profile.outer)
    {
        const double end = roundTo(a + od.length.nominal);
        double b = profile.blind && profile.firstEndLeft ? roundTo(axialTotal(profile) - boreDepth(profile)) : 0.;
        for (const auto& bore : profile.inner)
        {
            const double last = roundTo(b + bore.length.nominal);
            if (a <= last && b <= end && bore.diameter.nominal >= od.diameter.nominal)
                return false;
            b = last;
        }
        a = end;
    }
    return true;
}

double largestOuterLimit(const ProfileGeometry& profile)
{
    return detail::largestOuterLimitAt(profile.outer.size(), [&](std::size_t i)
    {
        const auto& diameter = profile.outer[i].diameter;
        return diameter.nominal + diameter.upper;
    });
}

double smallestBoreTarget(const ProfileGeometry& profile)
{
    return detail::smallestBoreTargetAt(profile.inner.size(), [&](std::size_t i) { return profile.inner[i].diameter.aim(); });
}
} // namespace pf::compute
