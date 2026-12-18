#include "compute/axial_profile.h"
#include "compute/shoulder_fillet.h"
#include "compute/axial_stock.h"
#include "compute/errors.h"
#include "compute/bore_pass_math.h"
#include "compute/bore_arc.h"
#include "compute/generation.h"
#include "compute/legacy_geometry_validation.h"
#include "compute/legacy_prepare.h"
#include "compute/meridian_curve.h"
#include "compute/meridian_profile.h"
#include "compute/meridian_fillet_edit.h"
#include "compute/meridian_finish_trial.h"
#include "compute/legacy_planning.h"
#include "compute/nc_post.h"
#include "compute/nc_circular_candidate.h"
#include "compute/nc_circular_verification.h"
#include "compute/nc_verify.h"
#include "compute/nc_words.h"
#include "compute/numerics.h"
#include "compute/passes.h"
#include "compute/profile_cut_check.h"
#include "compute/profile_geometry_validation.h"
#include "compute/profile_shape_readiness.h"
#include "compute/profile_dimensions.h"
#include "compute/profile_route.h"
#include "compute/profile_route_defaults.h"
#include "compute/profile_setup.h"
#include "compute/profile_preparation.h"
#include "compute/profile_prepare.h"
#include "compute/qualified_arc_clearance.h"
#include "compute/qualified_arc_identity.h"
#include "compute/qualified_arc_plan.h"
#include "compute/qualified_arc_post.h"
#include "compute/qualified_arc_verify.h"
#include "compute/sha256.h"
#include "compute/stock_setup.h"
#include "compute/sleeve_readiness.h"
#include "compute/transition_metrics.h"
#include "compute/tolerance_math.h"
#include "compute/wire_number.h"
#include "fixtures/profile_step_fixtures.h"
#include "fixtures/profile_plan_oracle.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>
#include <random>
#include <source_location>
#include <stdexcept>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
namespace c = pf::compute;

int failures = 0;
int assertions = 0;

void check(bool good, std::string_view what, std::source_location where = std::source_location::current())
{
    ++assertions;
    if (good)
        return;
    if (++failures <= 32)
        std::cerr << where.file_name() << ':' << where.line() << ": " << what << '\n';
}

void checkNear(double value, double expected, std::string_view label,
               std::source_location where = std::source_location::current())
{
    const bool good = std::abs(value - expected) <= 1.e-10;
    check(good, label, where);
    if (!good && failures <= 32)
        std::cerr << "  expected " << expected << ", got " << value << '\n';
}

template<class Call>
void checkError(c::ComputeErrorCode expected, Call&& action, std::string_view name,
                std::source_location where = std::source_location::current())
{
    try
    {
        std::forward<Call>(action)();
    }
    catch (const c::ComputeError& error)
    {
        check(error.code() == expected, name, where);
        return;
    }
    check(false, name, where);
}

void numerics()
{
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();

    // Binary-exact ties: 0.0625 mm is 62.5 micrometres; 0.03125 mm is 312.5 model ticks.
    for (const double sign : {-1., 1.})
    {
        const double halfMicronTie = sign * .0625;
        checkNear(c::roundTo(halfMicronTie), sign * .063, "signed half-micrometre rounds away from zero");
        checkNear(c::roundTo(std::nextafter(halfMicronTie, 0.)), sign * .062, "one double below tie");
        checkNear(c::roundTo(std::nextafter(halfMicronTie, sign * inf)), sign * .063, "one double above tie");
        const double halfTickTie = sign * .03125;
        check(c::dimensionTicks(halfTickTie) == sign * 313, "model tick tie away from zero");
        check(c::dimensionTicks(std::nextafter(halfTickTie, 0.)) == sign * 312, "model tick just below tie");
        check(c::dimensionTicks(std::nextafter(halfTickTie, sign * inf)) == sign * 313,
              "model tick just above tie");
    }
    checkNear(c::roundTo(-1.25, 1), -1.3, "custom rounding precision");
    check(c::dimensionTicks(100000.) == 1000000000, "positive dimension range limit is inclusive");
    check(c::dimensionTicks(-100000.) == -1000000000, "negative dimension range limit is inclusive");
    for (const auto invalid : {nan, inf, -inf, std::nextafter(100000., inf), std::nextafter(-100000., -inf)})
        checkError(c::ComputeErrorCode::DimensionOutOfRange, [&] { (void)c::dimensionTicks(invalid); },
                   "out-of-range dimension returns the typed failure");
    checkError(c::ComputeErrorCode::DimensionOutOfRange, [&] { (void)c::target(1., nan, 2.); },
               "out-of-range tolerance cannot leak a nominal value");

    // Exact contact in the joint regression: the two diameters are both 59.981 mm.
    checkNear(c::roundedDimensionSum({60., -.019, -59.980, -.001}), 0., "zero wall at an exact tolerance contact");
    checkNear(c::roundedDimensionSum({.0002, .0003}), .001, "do not round individual inputs to posted grid");
    checkNear(c::roundedDimensionSum({-.0002, -.0003}), -.001, "same rule on negative inputs");
    checkNear(c::roundedDimensionSum({.0002, .0002}), 0., "below half-micron sum");
    checkNear(c::target(0., 0., .001), .001, "positive tolerance midpoint tie");
    checkNear(c::target(0., -.001, 0.), -.001, "negative tolerance midpoint tie");
    checkNear(c::target(10., -.009, .008), 10., "midpoint rounded at a nonzero nominal");
    checkNear(c::target(10., -.010, .008), 9.999, "midpoint below the prior tie");
    checkNear(c::target(47.3, 0., 1.), 47.8, "one-sided real sleeve tolerance");
}

using Int = std::int64_t;

// Inputs are exact tenths of a micrometre, outputs exact micrometres. Choose the closest
// grid point by comparing two rational distances, not by using production floating rounding.
Int below(Int n, Int d)
{
    const Int q = n / d;
    return n % d < 0 ? q - 1 : q;
}
Int nearest(Int n, Int d)
{
    const Int lo = below(n, d);
    const Int hi = lo + 1;
    const Int left = n - lo * d;
    const Int right = hi * d - n;
    if (left == right)
        return n < 0 ? lo : hi;
    return left < right ? lo : hi;
}

std::vector<Int> referencePasses(Int begin, Int finish, Int depth, c::PassAxis axis)
{
    const Int last = nearest(finish, 10);
    if (begin == finish || (finish > begin && last * 10 <= begin) || (finish < begin && last * 10 >= begin))
        return {};
    const Int first = finish > begin ? below(begin, 10) : -below(-begin, 10);
    const Int allowed = depth * (axis == c::PassAxis::Diameter ? 2 : 1) / 10;
    // Find the minimal number of integer-micron intervals that can reach the endpoint.
    Int count = 1;
    while (count * allowed < std::abs(last - first))
        ++count;

    std::vector<Int> result;
    for (Int interval = 0; interval < count; ++interval)
    {
        const Int towardEnd = interval + 1;
        const Int towardStart = count - towardEnd;
        result.push_back(nearest(towardStart * first + towardEnd * last, count));
    }
    return result;
}

void checkPasses(Int begin, Int finish, Int depth, c::PassAxis axis)
{
    constexpr auto toValue = [](Int u) { return static_cast<double>(u) / 10000.; };
    const auto expected = referencePasses(begin, finish, depth, axis);
    const auto actual = c::passes(toValue(begin), toValue(finish), toValue(depth), axis);
    check(c::passCount(toValue(begin), toValue(finish), toValue(depth), axis) == static_cast<Int>(expected.size()),
          "pass count equals rational oracle");
    check(actual.size() == expected.size(), "number of emitted levels equals rational oracle");
    double prior = toValue(begin);
    const int factor = axis == c::PassAxis::Diameter ? 2 : 1;
    for (std::size_t i = 0; i < std::min(actual.size(), expected.size()); ++i)
    {
        checkNear(actual[i], static_cast<double>(expected[i]) / 1000., "emitted level equals rational oracle");
        check(finish > begin ? actual[i] > prior : actual[i] < prior, "motion progresses toward the endpoint");
        check(std::abs(actual[i] - prior) / factor <= toValue(depth) + 1.e-10,
              "coordinate change respects the entering cut's physical depth");
        prior = actual[i];
    }
}

void passes()
{
    check(c::passes(2.3, .2, .7, c::PassAxis::Z) == std::vector<double>{1.6, .9, .2},
          "standard axial passes unchanged");
    check(c::passes(60., 59.4, .1, c::PassAxis::Diameter) == std::vector<double>{59.8, 59.6, 59.4},
          "standard diameter passes unchanged");
    check(c::passes(.403, .2, .1015, c::PassAxis::Z) == std::vector<double>{.335, .268, .2},
          "archive depth .1015 and finishing face require three axial passes");
    check(c::passes(100., 100.406, .1015, c::PassAxis::Diameter) == std::vector<double>{100.203, 100.406},
          "keep the fourth depth decimal: X has an exact 0.203-mm upper increment");
    check(c::passCount(100., 100.406, .101, c::PassAxis::Diameter) == 3,
          "positive control: truncating .1015 really changes the X pass count");

    for (const auto axis : {c::PassAxis::Diameter, c::PassAxis::Z})
    {
        // Rotation of signed crossings, fractional incoming stock, exact finish ties, and no movement.
        constexpr std::array cases{
            std::array<Int, 3>{-914, 212, 31}, std::array<Int, 3>{212, -914, 31},
            std::array<Int, 3>{1914, -212, 95}, std::array<Int, 3>{-212, 1914, 95},
            std::array<Int, 3>{1000004, 1004010, 1003}, std::array<Int, 3>{1004014, 1000000, 1003},
            std::array<Int, 3>{-1004014, -1000000, 1003}, std::array<Int, 3>{-1000004, -1004010, 1003},
            std::array<Int, 3>{103, 105, 17}, std::array<Int, 3>{-103, -105, 17},
            std::array<Int, 3>{103, 104, 17}, std::array<Int, 3>{-103, -104, 17},
            std::array<Int, 3>{4030, 2000, 1015}, std::array<Int, 3>{2030, 2030, 1015}};
        for (const auto& test : cases)
            checkPasses(test[0], test[1], test[2], axis);

        const double depth = axis == c::PassAxis::Diameter ? .00075 : .0015;
        for (const int total : {399, 400, 401})
        {
            for (const double direction : {-1., 1.})
            {
                const double finish = direction * total / 1000.;
                check(c::passCount(0., finish, depth, axis) == total, "diagnostic count at 399/400/401");
                if (total < 401)
                {
                    const auto levels = c::passes(0., finish, depth, axis);
                    check(levels.size() == static_cast<std::size_t>(total), "399/400 levels are produced");
                    check(!levels.empty() && levels.back() == finish, "last allowed level hits the endpoint");
                }
                else
                    checkError(c::ComputeErrorCode::PassLimit, [&] { (void)c::passes(0., finish, depth, axis); },
                               "401 levels are rejected rather than returned partially");
            }
        }
        checkError(c::ComputeErrorCode::SubResolutionPass, [&] { (void)c::passes(0., 1., depth / 2, axis); },
                   "below one allowed physical micron step");
    }

    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    check(c::passCount(10000., -10000., 20000., c::PassAxis::Z) == 1, "inclusive pass coordinate range");
    for (const auto invalid : {nan, inf, -inf, std::nextafter(10000., inf), std::nextafter(-10000., -inf)})
    {
        checkError(c::ComputeErrorCode::InvalidPassParameters,
                   [&] { (void)c::passCount(invalid, 0., .1, c::PassAxis::Z); }, "invalid entering stock");
        checkError(c::ComputeErrorCode::InvalidPassParameters,
                   [&] { (void)c::passes(0., invalid, .1, c::PassAxis::Z); }, "invalid finishing coordinate");
    }
    for (const auto invalid : {0., -1., nan, inf, -inf})
        checkError(c::ComputeErrorCode::InvalidPassParameters,
                   [&] { (void)c::passes(1., 1., invalid, c::PassAxis::Z); }, "validate depth even for zero travel");
}

void checkRanges(const std::vector<c::AxialStock::Range>& actual, const std::vector<c::AxialStock::Range>& expected,
                 std::string_view name, std::source_location where = std::source_location::current())
{
    check(actual.size() == expected.size(), name, where);
    for (std::size_t i = 0; i < std::min(actual.size(), expected.size()); ++i)
    {
        checkNear(actual[i].begin, expected[i].begin, name, where);
        checkNear(actual[i].end, expected[i].end, name, where);
    }
}

void stock()
{
    using Bounds = c::AxialStock::Bounds;
    c::AxialStock outer(10., 100., false);
    outer.remove(0., 4., 80.);
    checkNear(outer.startingDiameter(0., 4., 50.), 80., "cut excludes standing wall touching its end");
    checkNear(outer.startingDiameter(0., 4., 50., Bounds::IncludeWalls), 100., "rapid includes the same wall");
    checkNear(outer.startingDiameter(0., std::nextafter(4., 0.), 50., Bounds::IncludeWalls), 80.,
              "a rapid stopping below the shoulder no longer sees the wall");
    outer.remove(6., 8., 75.);
    outer.remove(0., 4., 85.);
    checkRanges(outer.remaining(10., 90.), {{4., 6.}, {8., 10.}}, "remaining OD skips already cut stock");
    outer.flip(9.);
    checkRanges(outer.remaining(9., 90.), {{0., 1.}, {3., 5.}}, "reverse from finished face, clip material in the trim");
    checkNear(outer.startingDiameter(1., 3., 0.), 75., "new face sees reversed cut geometry");
    checkNear(outer.startingDiameter(1., 3., 0., Bounds::IncludeWalls), 100., "reversed walls still affect rapid");

    c::AxialStock bore(10., 30., true);
    bore.remove(2., 6., 40.);
    bore.remove(2., 6., 32.);
    checkNear(bore.startingDiameter(2., 6., 60.), 40., "boring cannot shrink a previously opened hole");
    checkNear(bore.startingDiameter(2., 6., 60., Bounds::IncludeWalls), 30., "bore rapid sees minimum at boundaries");
    checkRanges(bore.remaining(8., 35.), {{0., 2.}, {6., 8.}}, "remaining bore includes clipped tail");
    checkRanges(bore.remaining(9., 45.), {{0., 9.}}, "adjacent intervals that both need work coalesce");

    c::AxialStock fractional(12., 100., false);
    fractional.remove(.1204, 2.5736, 85.);
    fractional.flip(10.0002);
    checkRanges(fractional.remaining(12., 95.), {{0., 7.427}, {9.880, 10.}},
                "reverse fractional stock and round the transformed boundaries only");
}

void stockAgainstUnitCells()
{
    using Range = c::AxialStock::Range;
    using Bounds = c::AxialStock::Bounds;
    // Dense 1-mm cells form a second model of the envelope, independent of production's bands.
    std::mt19937 rng(0x5D1A);
    const auto randomBelow = [&](unsigned int cap) { return static_cast<int>(rng() % cap); };
    for (const bool inside : {false, true})
    for (int example = 0; example < 32; ++example)
    {
        std::vector<double> cells(16, 60.);
        c::AxialStock stock(16., 60., inside);
        for (int edit = 0; edit < 12; ++edit)
        {
            if (edit == 5 || edit == 8)
            {
                const int finished = static_cast<int>(cells.size()) - randomBelow(3);
                stock.flip(static_cast<double>(finished));
                cells.resize(static_cast<std::size_t>(finished));
                std::reverse(cells.begin(), cells.end());
            }
            const int start = randomBelow(static_cast<unsigned int>(cells.size()));
            const int end = start + 1 + randomBelow(static_cast<unsigned int>(cells.size()) - start);
            const double diameter = 40. + randomBelow(41);
            stock.remove(start, end, diameter);
            for (int i = start; i < end; ++i)
            {
                auto& cell = cells[static_cast<std::size_t>(i)];
                if (inside ? cell < diameter : cell > diameter)
                    cell = diameter;
            }

            const int begin = randomBelow(static_cast<unsigned int>(cells.size()));
            const int limit = begin + 1 + randomBelow(static_cast<unsigned int>(cells.size()) - begin);
            const double target = 40. + randomBelow(41);
            auto compareBounds = [&](Bounds bounds)
            {
                double expected = target;
                const int extend = bounds == Bounds::IncludeWalls ? 1 : 0;
                for (int i = std::max(0, begin - extend); i < std::min(limit + extend, static_cast<int>(cells.size())); ++i)
                {
                    const double cell = cells[static_cast<std::size_t>(i)];
                    expected = inside ? std::min(expected, cell) : std::max(expected, cell);
                }
                checkNear(stock.startingDiameter(begin, limit, target, bounds), expected, "wall vs strict unit-cell oracle");
            };
            compareBounds(Bounds::Interior);
            compareBounds(Bounds::IncludeWalls);

            std::vector<Range> expected;
            for (int i = 0; i < limit; ++i)
            {
                const double cell = cells[static_cast<std::size_t>(i)];
                if (!(inside ? cell < target : cell > target))
                    continue;
                if (expected.empty() || expected.back().end != i)
                    expected.push_back({static_cast<double>(i), static_cast<double>(i + 1)});
                else
                    expected.back().end += 1.;
            }
            checkRanges(stock.remaining(limit, target), expected, "clipped/coalesced residual unit-cell oracle");
        }
    }
}
#include "geometry_tests.inc"
#include "meridian_curve_tests.inc"
#include "meridian_profile_tests.inc"
#include "meridian_fillet_edit_tests.inc"
#include "meridian_finish_trial_tests.inc"
#include "stock_setup_tests.inc"
#include "sleeve_readiness_tests.inc"
#include "tolerance_math_tests.inc"
#include "nc_words_tests.inc"
#include "profile_setup_tests.inc"
#include "nc_post_tests.inc"
#include "nc_verify_tests.inc"
#include "linear_rejects_arcs_tests.inc"
#include "nc_circular_candidate_tests.inc"
#include "nc_circular_verification_tests.inc"
#include "qualified_arc_post_tests.inc"
#include "qualified_arc_verify_tests.inc"
#include "qualified_arc_plan_tests.inc"
#include "qualified_arc_clearance_tests.inc"
#include "arc_production_nc_tests.inc"
#include "arc_production_plan_tests.inc"
#include "nc_verify_context_tests.inc"
#include "legacy_wire_e2e_tests.inc"
#include "legacy_tooling_tests.inc"
#include "raw_legacy_preparation_tests.inc"
#include "profile_geometry_validation_tests.inc"
#include "profile_shape_readiness_tests.inc"
#include "legacy_geometry_validation_tests.inc"
#include "profile_dimensions_tests.inc"
#include "profile_route_tests.inc"
#include "profile_route_defaults_tests.inc"
#include "bore_pass_math_tests.inc"
#include "profile_cut_check_tests.inc"
#include "profile_prepared_e2e_tests.inc"
#include "shoulder_fillet_tests.inc"
#include "bore_arc_tests.inc"
#include "profile_fixture_release_tests.inc"
#include "profile_preparation_tests.inc"
#include "profile_process_readiness_tests.inc"
#include "raw_profile_preparation_tests.inc"
#include "prepared_timing_guards_tests.inc"
} // namespace

int main()
{
    const auto run = [](std::string_view label, auto test)
    {
        try
        {
            test();
        }
        catch (const std::exception& error)
        {
            check(false, label);
            std::cerr << "  unexpected exception: " << error.what() << '\n';
        }
    };
    run("numerics", numerics);
    run("passes", passes);
    run("axial stock boundaries and flip", stock);
    run("axial stock unit-cell oracle", stockAgainstUnitCells);
    run("axial profile geometry", axialProfileGeometry);
    run("fixed sleeve stock/setup", sleeveStockSetup);
    run("legacy tooling and holder readiness", legacyTooling);
    run("raw fixed sleeve preparation through verified wire release", rawLegacyPreparation);
    run("fixed sleeve blank selection and manufacturing readiness", sleeveReadiness);
    run("numeric tolerance table and deviations", toleranceMath);
    run("NC block lexing", ncWords);
    run("profiled stock and setup", profileSetupCalculation);
    run("native NC wire and revision", ncPostWire);
    run("NC modal verification", ncVerifyModal);
    run("linear NC mode refuses arc words without cutting", linearReaderRejectsArcs);
    run("isolated exact-lattice circular wire candidates", ncCircularCandidate);
    run("independent circular wire verification", ncCircularVerification);
    run("two whole offline arc programs and revision", qualifiedArcPost);
    run("independent whole offline arc program replay", qualifiedArcVerify);
    run("isolated physical arc job planning", qualifiedArcPlanning);
    run("continuous offline nose, holder and jaw clearance", qualifiedArcClearance);
    run("two project arc programs and decoded frame metadata", arcProductionNc);
    run("parameterized analytic finish and swept clearance", arcProductionPlanning);
    run("finite NC verification context", ncVerifyContextSanity);
    run("fixed sleeve native planning, posting and verification", legacyWireEndToEnd);
    run("profile geometry tolerance validation", profileGeometryValidation);
    run("legacy sleeve numerical geometry", legacyGeometryValidation);
    run("profile shape checks and ordered editor diagnostics", profileShapeReadiness);
    run("exact analytic meridian lines, circular arcs and reflections", meridianCurves);
    run("closed analytic meridians and continuous wall proof", meridianProfiles);
    run("transactional native analytic fillet radius", meridianFilletEdit);
    run("isolated analytic tool-center finish trace", meridianFinishTrial);
    run("profile setup access and stable cut order", profileRoute);
    run("default route, first-end reversal, and initial drill", profileRouteDefaults);
    run("shared bore-end and virtual tip reach", borePassMath);
    run("profile dimensions, standard tolerances and axial closure", profileDimensions);
    run("profile tool demands, setup checks and bore splits", profileCutChecks);
    run("prepared genuine STEP profiles end to end", profilePreparedEndToEnd);
    run("ordinary rounded shoulder geometry and compensation", shoulderFillet);
    run("recessed bore tool paths on the NC lattice", boreArcLattice);
    run("exact calculated fixtures for both posted profiles", profileFixtureRelease);
    run("profile stock normalization and joint setup assignment", profilePreparation);
    run("raw profile stock, tools and route readiness", profileProcessReadiness);
    run("raw authentic STEP inputs through two verified CNC programs", rawProfilePreparation);
    run("retained planned timings are finite and consistent", preparedTimingGuards);
    std::cout << "ParamForge.Compute: " << assertions << " assertions, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
