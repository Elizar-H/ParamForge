#pragma once
#include "model.h"
#include "compute/axial_profile.h"
#include "compute/cut_stages.h"

namespace pf
{
struct ProfileSize
{
    double nominal = 0, lower = 0, upper = 0;
    QString grade = {};
    double aim() const
    {
        return target(nominal, lower, upper);
    }
};
struct Chamfer
{
    double axial = 0, radial = 0; // Legs in mm. The radial leg is a radius difference.
    bool present() const { return axial > 0 && radial > 0; }
};
struct Land
{
    QString id;
    ProfileSize diameter, length;
    QString name = {};
    Chamfer frontChamfer{}, backChamfer{}; // At the theoretical ends of this land, in chain order.
    double shoulderRadius = 0; // Concave quarter fillet, owned by the smaller OD.
    compute::BoreArcSpec boreArc{};
};
struct ProfileTool
{
    struct DrillPoint
    {
        double diameter, angle; // Full included angle in degrees.
        bool operator==(const DrillPoint&) const = default;
    };
    QString id, name;
    bool internal = false;
    int number = 1, corrector = 1;
    double minBore = 0, reach = 0;
    bool fitsStockOpening(const Calculations& c) const { return !internal || c.clearIn >= minBore - 1.e-8; }
    double noseRadius = .4;
    double grooveWidth = 0; // Axial insert width. Z is referenced to its front edge.
    std::optional<DrillPoint> drill = {};
    bool operator==(const ProfileTool&) const = default;
    int plungeColumns(double width) const;
};
struct SurfaceCut
{
    QString surface, setup, tool;
    bool finishPass = true;
    double depth = 2, feed = .2, finishFeed = .1, speed = 100;
    QString finishTool = {}; // Empty follows the primary tool, including after reassignment.

    int fixedRpm = 0; // Zero calculates spindle speed from cutting speed and the transition diameter.
    double spindleRpm(double diameter, double limit) const;
    bool sameSpindleMode(const SurfaceCut& other) const
    {
        return fixedRpm == other.fixedRpm && (fixedRpm || speed == other.speed);
    }
    const QString& toolFor(bool finishing) const
    {
        return compute::cutToolFor(*this, finishing);
    }
    bool usesTool(const QString& id) const { return compute::cutStages(*this, id) != compute::CutStages::None; }
    QStringList assignedTools() const
    {
        return tool == toolFor(true) ? QStringList{tool} : QStringList{tool, finishTool};
    }
};
struct TurningProfile
{
    struct AxialDrilling
    {
        QString tool;
        double feed = 0;
        int rpm = 0; // Zero uses the cutting speed and the selected drill diameter.
        double speed = 0;
        SurfaceCut asCut() const;
    };
    QVector<Land> outer, inner; // From the front datum toward the chuck.
    QVector<ProfileTool> tools;
    QVector<SurfaceCut> cuts;
    AxialDrilling drilling;
    void setDrillRpm(int rpm);
    bool needsDrilling(const Parameters& p) const { return !inner.isEmpty() && p.n("stockBore") == 0; }
    void orderCuts();
    bool firstEndLeft = false; // Relative to the part drawing. Chains start at the working datum.
    QString leftFaceName, rightFaceName;
    QString derivedBoreId;
    std::optional<compute::ProfileDrillPoint> blind;
    double boreDepth(bool calculated = false) const;
    qsizetype derivedBoreIndex() const;
    bool derivedBoreLength(const QString& id) const;
    bool hasShoulderFillet() const;
    bool hasBoreArc() const;
    void reverseGeometry();
    void changeFirstEnd(const Parameters&);
    double total(bool calculated = false) const;
    double largestOuterLimit() const;
    double smallestBoreTarget() const;
    double suggestedOpening() const;
    const Land* land(const QString& id) const;
    const ProfileTool* tool(const QString& id) const;
    QStringList boresUsing(const QString& toolId) const;
    QString label(const QString& surface) const;
    QString datumCaption(bool back) const;
    bool externalGroove(const QString& surface) const;
    bool matchesToolType(const QString& surface, const ProfileTool&) const;
    bool continuesToPartingPlane(const SurfaceCut&) const;
    std::pair<double, double> span(const QString& surface) const;
    struct BorePassEnd
    {
        double depth, runout = 0, availableRunout = 0;
    };
    BorePassEnd borePassEnd(const QString& surface, bool flipped, double noseRadius, double trimAllowance) const;
    // A through bore always follows the far end when an outside land changes length.
    void resolveSizes();
    // Unlike editing a length, moving a boundary leaves all other axial coordinates fixed.
    std::optional<TurningProfile> movedEdge(const QString& id, bool diameter, double nominal) const;
    QJsonObject json() const;
    static TurningProfile fromJson(const QJsonObject&);
};
bool hasProfile(const Parameters&);
TurningProfile profileOf(const Parameters&);
void proposeRoute(TurningProfile&, const Parameters&);
QString accessibleSetup(const TurningProfile&, const QString& surface);
bool canApproach(const TurningProfile&, const QString& surface, const QString& setup);
QStringList setupProblems(const TurningProfile&, const SurfaceCut&, const Parameters&, const Calculations&,
                          bool reportMissingGrip = true);
struct SplitBore
{
    double frontDepth, backDepth, overlap;
};
QHash<QString, SplitBore> splitBores(const TurningProfile&, const Parameters&, const Calculations&);
struct ToolDemand
{
    double depth = 0, grooveWidth = 0;
    bool tooDeep(const ProfileTool& t) const { return depth > t.reach + (t.internal ? 1.e-8 : .00001); }
    bool tooNarrow(const ProfileTool& t) const { return grooveWidth < t.grooveWidth - .00001; }
};
ToolDemand toolDemand(const TurningProfile&, const SurfaceCut&, const ProfileTool&, const Parameters&,
                      const QHash<QString, SplitBore>&);
Parameters resolveProfile(Parameters);
inline constexpr double ProfileGripLength = 25;
inline constexpr double ProfileOuterStockAllowance = 4, ProfileBoreStockAllowance = 2;
inline constexpr double StandardDrillDiameters[] = {6., 8., 10., 12., 16., 20., 25., 28., 32., 40., 44., 45.};
inline constexpr double StandardDrillAngle = 118., StandardDrillReach = 150.;
QString drillName(double diameter);
void proposeInitialStock(TurningProfile&, Parameters&);
std::optional<Calculations> oppositeGrip(const TurningProfile&, const Parameters&);
QString profileGripProblem(const TurningProfile&, const Calculations&, const std::optional<Calculations>& opposite,
                           const QString& second);
Calculations profileCalculations(const Parameters&, const TurningProfile&);
QVector<Error> profileChamferProblems(const TurningProfile&, bool calculated = false);
QVector<Error> validateProfile(const Parameters&, QVector<Plan>* plans = nullptr);
// Check the proposed assignment on a copy, including automatic setups and split bores.
QString boringReplacementProblem(const Parameters&, const QString& oldId, const ProfileTool& next,
                                 TurningProfile* updated = nullptr);
QVector<Plan> profilePlans(const Parameters&, const Calculations&);
QVector<Operation> profileOperations(const Project&);
} // namespace pf
