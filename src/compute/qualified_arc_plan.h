#pragma once

#include "meridian_profile.h"
#include "qualified_arc_job.h"

namespace pf::compute::qualified_job
{
// Every physical integer below uses 1/20000 mm (Z and radial R), except
// feed (wire 1/10000 mm/rev), spindle rpm, and the station/corrector numbers.
enum class ArcStockPreparation { Undeclared, LocalizedNormalShellAndRearTail };
enum class ArcHandling { Undeclared, ManualPartAndTurnOverWithRearTail };
enum class ArcSetupDatum { Undeclared, FrontAimAtZZero, ReflectedRearAimAtZZero };
enum class ArcNoseSector { Undeclared, OdSouthWest210Degrees, FacingNegativeZHalf };

struct ArcStockEvidence
{
    ArcStockPreparation preparation = ArcStockPreparation::Undeclared;
    ArcHandling handling = ArcHandling::Undeclared;
    // The named preturned blank has a constant positive outward normal
    // layer over the whole selected fillet and these two straight windows.
    // Everything else conforms to Aim, except the rear axial tail.
    std::int64_t normalAllowance = 0, coatedBefore = 0, coatedAfter = 0, rearTail = 0;
};

struct ArcToolEvidence
{
    std::string installationId;
    int station = 0, corrector = 0, rpm = 0, maxRpm = 0;
    std::int64_t feedQTicks = 0, maxFeedQTicks = 0, maxFinishDepth = 0;
    std::int64_t noseRadius = 0;
    ArcNoseSector cuttingSector = ArcNoseSector::Undeclared;
    std::optional<XzTickPoint> centerToCommanded;
    // Conservative physical holder box relative to the nose center; proven
    // subset here extends only in +Z/+R. Nose's noncutting sector is separate.
    std::optional<Bounds> holderFromCenter;
};

struct ArcSetupEvidence
{
    ArcSetupDatum datum = ArcSetupDatum::Undeclared;
    std::optional<XzTickPoint> park, knownStart;
    Bounds travel; // commanded soft limit, not a holder/jaw envelope
    // Explicit physically clear space apart from the modeled stock and jaws.
    // The rear face test may allow the nose over the axis (signed R geometry).
    std::optional<Bounds> clearEnvelope;
    std::int64_t jawFrontZ = 0, gripLength = 0, minimumGrip = 0, gripRadius = 0;
    std::int64_t clearance = 0;
    ArcToolEvidence tool;
};

struct ArcPlanningInput
{
    XzArcContract controller = XzArcContract::Unknown;
    std::string sourceSha256, evidenceSha256, qualificationId;
    std::string outerEdgeId;
    std::int64_t leadBefore = 0, leadAfter = 0;
    ArcStockEvidence stock;
    ArcSetupEvidence front, rear;
};

enum class ArcPlanningIssueCode
{
    UnsupportedController,
    MissingQualificationIdentity,
    UnsupportedAim,
    UnrepresentableGeometry,
    MissingStockOrTransfer,
    InvalidDatum,
    UnsupportedTool,
    InsufficientGrip,
    InvalidStartOrTravel,
    UnsupportedStockAmount,
    InsufficientLeads,
    UnprovedNoseSector,
    UnprovedClearance,
    OffGridOrOutOfTravel,
};

struct ArcPlanningIssue
{
    ArcPlanningIssueCode code;
    std::string setup, transition;
};
struct ArcPlanningResult
{
    std::optional<Plan> plan;
    std::optional<ArcPlanningIssue> issue;
};

// Deterministic two-setup engineering proof for the explicit bounded abstract
// job above, not an actual tool calibration or machine qualification. No app
// schema, project, card, text, simulation, motion or publication is authorized.
ArcPlanningResult planOfflineQualifiedArc(const MeridianProfile& aim, const ArcPlanningInput&);
} // namespace pf::compute::qualified_job
