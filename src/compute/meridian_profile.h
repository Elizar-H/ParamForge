#pragma once

#include "meridian_curve.h"
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace pf::compute
{
enum class MeridianProfileRole { Source, Nominal, Aim };
enum class MeridianBoundaryRole { Outer, Inner, FrontFace, BackFace, Axis };
enum class MeridianProfileCapability { AnalyticPreview, CertifiedMonotoneSection };

struct MeridianVertex
{
    std::string id;
    Point point;
};
struct MeridianEdge
{
    std::string id, featureId, fromVertexId, toVertexId;
    MeridianCurve curve;
    MeridianBoundaryRole role = MeridianBoundaryRole::Outer;
};
struct MeridianProfileInput
{
    double length = 0;
    MeridianProfileRole role = MeridianProfileRole::Nominal;
    std::vector<MeridianVertex> vertices;
    // Outer and inner/axis are listed from Z=0 to Z=-length. Faces close
    // this contour with front I->O and back O->I traversal respectively.
    std::vector<MeridianEdge> outer, inner;
    std::optional<MeridianEdge> frontFace, backFace, axis;
};
struct MeridianProfileTolerance
{
    double absoluteMm = 1.e-8;
    double relative = 1.e-12;
};

enum class MeridianProfileIssueCode
{
    InvalidLength,
    InvalidTolerance,
    MissingOuter,
    InvalidVertex,
    DuplicateVertex,
    InvalidEdge,
    DuplicateEdge,
    UnknownVertex,
    VertexPointMismatch,
    WrongBoundaryRole,
    DisconnectedChain,
    InvalidDatum,
    MissingClosure,
    InvalidClosure,
    UnexpectedAxis,
    AxisContact,
    BacktrackingShoulder,
    AxialFold,
    WallContact,
    ShoulderContact,
    WallUncertain,
};
struct MeridianProfileIssue
{
    MeridianProfileIssueCode code;
    std::string edgeId, otherEdgeId;
    std::optional<MeridianCurveError> curveError;
    double z = 0, value = 0;
};
struct MeridianWallWitness
{
    double radialWall = 0, z = 0;
    std::string outerEdgeId, innerEdgeId;
    bool commonShoulder = false;
};

struct MeridianProfileBuild;
class MeridianProfile
{
  public:
    MeridianProfile(const MeridianProfile&) = default;
    MeridianProfile(MeridianProfile&&) noexcept = default;
    MeridianProfile& operator=(const MeridianProfile&) = default;
    MeridianProfile& operator=(MeridianProfile&&) noexcept = default;

    double length() const { return data.length; }
    MeridianProfileRole role() const { return data.role; }
    std::span<const MeridianVertex> vertices() const { return data.vertices; }
    std::span<const MeridianEdge> outer() const { return data.outer; }
    std::span<const MeridianEdge> inner() const { return data.inner; }
    const std::optional<MeridianEdge>& frontFace() const { return data.frontFace; }
    const std::optional<MeridianEdge>& backFace() const { return data.backFace; }
    const std::optional<MeridianEdge>& axis() const { return data.axis; }
    MeridianProfileCapability capability() const { return kind; }
    const std::optional<MeridianWallWitness>& minimumWall() const { return wall; }

  private:
    MeridianProfile(MeridianProfileInput, MeridianProfileCapability, std::optional<MeridianWallWitness>);
    MeridianProfileInput data;
    MeridianProfileCapability kind;
    std::optional<MeridianWallWitness> wall;

    friend MeridianProfileBuild makeMeridianProfile(MeridianProfileInput, MeridianProfileTolerance);
    friend MeridianProfileBuild mirrorMeridianProfile(const MeridianProfile&, MeridianProfileTolerance);
};

struct MeridianProfileBuild
{
    std::optional<MeridianProfile> profile;
    std::vector<MeridianProfileIssue> issues;
};

// Validates exact identity/continuity before numerical geometry. A folded
// contour is preserved for analytic preview but is not a certified solid.
// Neither result admits CNC release. Source, Nominal and Aim are separate values.
MeridianProfileBuild makeMeridianProfile(MeridianProfileInput, MeridianProfileTolerance = {});
MeridianProfileBuild mirrorMeridianProfile(const MeridianProfile&, MeridianProfileTolerance = {});

enum class MeridianJoinKind { Disconnected, Corner, Tangent };
MeridianJoinKind meridianJoin(const MeridianEdge&, const MeridianEdge&, double angularTolerance = 1.e-10);

// Analytic volume of a certified closed section, in mm³. Throws if the
// input is only a preview or a near-degenerate integral cannot be resolved.
double meridianVolume(const MeridianProfile&);
} // namespace pf::compute
