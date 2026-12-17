#pragma once

#include "axial_profile.h"
#include "tolerance_math.h"
#include <algorithm>
#include <cstddef>
#include <functional>
#include <optional>
#include <utility>

namespace pf::compute
{
enum class ProfileLandChain { Outer, Inner };
enum class ProfileSizeSlot { Diameter, Length };
enum class ProfileSizeSource { StandardTolerance, ClosingBore };

struct ProfileGrade
{
    TolerancePosition position;
    int grade;
};

struct ProfileSizeChange
{
    ProfileLandChain chain;
    std::size_t index;
    ProfileSizeSlot slot;
    SizeSpec size;
    ProfileSizeSource source;
};

using ProfileGradeLookup = std::function<std::optional<ProfileGrade>(ProfileLandChain, std::size_t, ProfileSizeSlot)>;
using ProfileSizeSink = std::function<void(const ProfileSizeChange&)>;

std::optional<std::size_t> closingBoreIndex(const ProfileGeometry&);
std::pair<double, double> profileGradeDeviations(double nominal, ProfileLandChain, ProfileSizeSlot, ProfileGrade);
// A missing grade retains manual deviations. A provider can parse lazily: closing-bore length grades
// are never read. The sink reports successful mutations immediately, before any later failure.
void resolveProfileDimensions(ProfileGeometry&, const ProfileGradeLookup& = {}, const ProfileSizeSink& = {});
enum class ProfileLandSizeIssue { InvalidDiameter, InvalidLength, NonPositiveSpan };
using ProfileLandSizeSink = std::function<void(ProfileLandSizeIssue)>;
bool profileSizeWithinRange(const SizeSpec&);
bool profileSpanHasPositiveLength(std::pair<double, double>);
bool profileTotalWithinRange(double);
// The adapter handles names and identifiers first; this visit emits numeric issues in land order.
void visitProfileLandSizeIssues(const ProfileGeometry&, ProfileLandChain, std::size_t, const ProfileLandSizeSink&);
// Interactive acceptance only: owner-visible nominal lengths and a strictly positive nominal wall,
// including on shared shoulders. The full process/tolerance and chamfer checks are separate.
bool editorAllowsNominalProfile(const ProfileGeometry&);
double largestOuterLimit(const ProfileGeometry&);
double smallestBoreTarget(const ProfileGeometry&);

namespace detail
{
// Borrow native or adapter diameters without copying a whole profile for these queries.
template<class UpperLimitAt> double largestOuterLimitAt(std::size_t count, UpperLimitAt&& upperLimitAt)
{
    double limit = 0;
    for (std::size_t i = 0; i < count; ++i)
        limit = std::max(limit, upperLimitAt(i));
    return limit;
}
template<class AimAt> double smallestBoreTargetAt(std::size_t count, AimAt&& aimAt)
{
    if (count == 0)
        return 0;
    double bore = aimAt(0);
    for (std::size_t i = 0; i < count; ++i)
        bore = std::min(bore, aimAt(i));
    return bore;
}
} // namespace detail
} // namespace pf::compute
