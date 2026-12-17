#pragma once

#include "stock_setup.h"
#include <vector>

namespace pf::compute
{
enum class SleeveGeometryField { Length, BoreDiameter, CounterboreDiameter, CounterboreDepth, BodyDiameter, FlangeWidth };

enum class SleeveGeometryReason
{
    FlangeNotShorterThanPart,
    CounterboreNotShallowerThanPart,
    BodyNotSmallerThanFlange,
    BoreNotSmallerThanCounterbore,
    BoreNotSmallerThanBody,
    CounterboreNotSmallerThanFlange,
    CounterboreNotSmallerThanBodyPastFlange,
    TolerancedFlangeNotShorterThanPart,
    TolerancedCounterboreNotShallowerThanPart,
    TolerancedBodyNotSmallerThanFlange,
    TolerancedBoreNotSmallerThanCounterbore,
    BodyWallBelowMinimum,
    FlangeWallBelowMinimum,
    BodyCounterboreWallBelowMinimum,
    OutsideShoulderLacksFlat,
    InsideShoulderLacksFlat,
    SecondSetupTailTooShort,
    BodyStraightTooShort,
    FlangeWidthTooSmallForFillet,
    CounterboreTooShallowForFillet,
};

struct SleeveGeometryIssue
{
    SleeveGeometryReason reason;
    SleeveGeometryField field;
};

// The caller checks schema/ranges first. Groups are separate so it can retain
// the order of other independent stock, tool and route diagnostics.
std::vector<SleeveGeometryIssue> sleeveNominalGeometryIssues(const SleeveStockInput&);
std::vector<SleeveGeometryIssue> sleeveToleranceGeometryIssues(const SleeveStockInput&);
std::vector<SleeveGeometryIssue> sleeveFinishingGeometryIssues(const SleeveStockInput&, double secondClampEnd);
// Drawing admission is an independent rule; a drawable part need not be manufacturable.
bool sleeveDrawableGeometry(const SleeveStockInput&);
} // namespace pf::compute
