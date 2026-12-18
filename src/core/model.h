#pragma once

#include "compute/nc_plan.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QStringList>
#include <QVector>
#include <initializer_list>
#include <optional>
#include <utility>

namespace pf
{
inline constexpr auto Version = PARAMFORGE_VERSION;

const QJsonObject& schema();
QString number(double value, int decimals = 4);
QString localized(double value, int decimals = 4);
double roundTo(double value, int decimals = 3);
double target(double nominal, double lower, double upper);
qint64 dimensionTicks(double value);
double roundedDimensionSum(std::initializer_list<double> terms);

struct Field
{
    QString key, label, unit, note;
    double minimum = 0, maximum = 0;
};
struct Dimension
{
    QString key, nominal, lower, upper, designation;
    QStringList positions;
};
const QVector<Field>& fields();
const QVector<Dimension>& dimensions();
const Field& field(const QString& key);
const Dimension& dimension(const QString& key);

QString stockAutoFlag(const QString& field);
class Parameters
{
  public:
    Parameters();
    explicit Parameters(const QJsonObject& overrides);
    double n(const QString& key) const;
    QString s(const QString& key) const;
    bool b(const QString& key) const;
    void set(const QString& key, const QJsonValue& value);
    const QJsonObject& json() const
    {
        return values;
    }
    bool operator==(const Parameters& other) const = default;

  private:
    QJsonObject values;
};

QString sleeveDimensionLabel(const Parameters&, const QString& key);

struct Error
{
    QString field, message;
    QString toolId = {};
    QStringList affectedBores = {};
};
struct Calculations
{
    double stockLength = 0, cutLength = 0, clearOut = 0, clearIn = 0;
    double boreEntryDiameter = 0, drillDepth = 0; // Opening before boring and depth to the drill point.
    double totalCutMinutes = 0, targetBoreDiameter = 0, targetCounterboreDiameter = 0;
    double targetFlangeDiameter = 0, targetLength = 0, targetCounterboreDepth = 0;
    double cutoffWidth = 3, partingFrontZ = 0, partingBackZ = 0, jawsFrontZ = 0;
    double rawStockLength = 0, stockOverhang = 0, gripLength = 0, chuckClearance = 0;
    double secondClampStart = 0, secondClampEnd = 0, availableSecondGrip = 0;
    qsizetype firstGripLand = -1, lastGripLand = -1;
    double softJawPocketDiameter = 0, softJawPocketDepth = 0;
    double targetBodyDiameter = 0, targetFlangeWidth = 0;
    QJsonObject json() const;
    bool operator==(const Calculations&) const = default;
};
struct Move
{
    double x = 0, z = 0;
    QString mode, transition;
    int line = 0;
    std::optional<double> feed;
    double rpm = 0;
    std::optional<compute::NcArcCenter> center = {};
    bool operator==(const Move&) const = default;
};
struct ParsedCircularArc
{
    double z = 0, r = 0, signedSweepRadians = 0; // Physical center and sweep in the Z/R plane.
    bool operator==(const ParsedCircularArc&) const = default;
};
struct ParsedMove
{
    double x = 0, z = 0;
    QString mode;
    int line = 0, physicalLine = 0, tool = 0;
    std::optional<double> feed, rpm;
    std::optional<ParsedCircularArc> circle = {};
    bool operator==(const ParsedMove&) const = default;
};
struct Transition
{
    QString id, title, tool, kind;
    double diameter = 0, startDiameter = 0, rpm = 0, feed = 0, depth = 0;
    double referenceDiameter = 0, zStart = 0, zEnd = 0, cutMinutes = 0;
    QVector<double> passes;
    QVector<int> blocks;
    QString surface, toolName;
    QString templateRow; // Stable key of a saved sleeve card, independent of the current NC order.
    int corrector = 1;
    bool finishing = false, finishesShoulder = false;
    bool splitBore = false;
    bool endChamfer = false;
    double axialAllowance = 0;
    // One radial level may require several plunges. Each stroke covers a
    // consecutive range of motion blocks, including its approach and return.
    struct Stroke
    {
        double coordinate;
        int moveCount = 0;
        double cutMinutes = 0;
        bool operator==(const Stroke&) const = default;
    };
    QVector<Stroke> strokes;
    QStringList sharedSurfaces = {};
    QStringList coveredSurfaces() const { return QStringList{surface} + sharedSurfaces; }
    bool covers(const QString& key) const { return key == surface || sharedSurfaces.contains(key); }
    QString surfaceIn(const QStringList& ids) const
    {
        if (ids.contains(surface))
            return surface;
        for (const auto& key : sharedSurfaces)
            if (ids.contains(key))
                return key;
        return {};
    }
    int passCount() const { return int(strokes.isEmpty() ? passes.size() : strokes.size()); }
    QString sleeveSurface() const;
    double actualMaximumDepth() const;
    bool operator==(const Transition&) const = default;
};
struct Operation
{
    QString code, title, kind, description;
    QString additionId = {}, workplace = {};
    QString baseCode = {}; // Stable key of a generated operation, independent of route order.
    bool operator==(const Operation&) const = default;
};
struct Setup
{
    QString id;
    bool flipped = false;
    double stockFrontZ = 0, jawsFrontZ = 0, gripLength = 0;
    double gripDiameter = 0, rearZ = 0;
    bool operator==(const Setup&) const = default;
};
enum class InstructionKind
{
    Prepare,
    Diameter,
    CoolantOff,
    Stop,
    Tool,
    GeometryOffset,
    ApproachFront,
    CoolantOn,
    Speed,
    FeedPerRevolution,
    FeedPerMinute,
    Comment,
    Motion,
    End
};
struct Instruction
{
    InstructionKind kind;
    Move motion;
    int tool = 0;
    double value = 0;
    QString text = {};
    int corrector = 1;
};
struct Plan
{
    Setup setup;
    struct Blank
    {
        double frontZ, rearZ, jawsZ, outerDiameter, innerDiameter;
    };
    std::optional<Blank> blank;
    QVector<Transition> transitions;
    QVector<Instruction> instructions;
    QString profileSummary;
};
struct Verification
{
    bool ok = false;
    QStringList errors;
    QVector<ParsedMove> moves;
    double cutMinutes = 0;
    bool operator==(const Verification&) const = default;
};
struct Program
{
    QString setupId, name, fileName, text;
    Setup setup;
    QVector<Move> moves;
    QVector<Transition> transitions;
    Verification verification;
    bool operator==(const Program&) const = default;
};
struct Project
{
    QString id, ncRevision;
    Parameters parameters;
    Calculations calculations;
    QVector<Operation> operations;
    QVector<Program> programs;
    bool analyticMachining = false; // View/model discriminator, not a clearance or release permission.
    // Compare the working state, not its deliberately lossy compatibility JSON.
    bool operator==(const Project&) const = default;
};
struct Generation
{
    QVector<Error> errors;
    std::optional<Project> project;
    bool ok() const
    {
        return project.has_value() && errors.isEmpty();
    }
};

} // namespace pf
