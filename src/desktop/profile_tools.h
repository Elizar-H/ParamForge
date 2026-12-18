#pragma once
#include "core/turning_profile.h"
#include <QIcon>

namespace pf::ui
{
enum class ToolKind { Outside, Boring, Grooving, Drill };
ToolKind toolKind(const ProfileTool&);
ToolKind requiredToolKind(const TurningProfile&, const QString& surface);
QString toolKindName(ToolKind);
struct ToolReachText
{
    QString label, hint;
};
ToolReachText toolReachText(ToolKind);
QString toolSize(const ProfileTool&);
QIcon toolIcon(ToolKind, Qt::Orientation orientation = Qt::Horizontal);
std::optional<ProfileTool> copyForProject(const TurningProfile&, ProfileTool);

struct BorePreview
{
    QString setup, depth, issue;
};
QHash<QString, BorePreview> previewBores(Parameters, TurningProfile, const ProfileTool&, const QStringList& surfaces,
                                        bool finishing = false, const QString& replacing = {});

struct ToolFitSummary
{
    int uses;
    bool offersReplacement;
    QString summary, details;
    // Limits of the actual assignments. Zero when no comparison applies.
    double openingOrWidth = 0;
    double requiredDepth = 0;
};

// The replacement dialog previews the same assessment on a proposed assignment.
ToolFitSummary describeToolFit(const ProfileTool&, const TurningProfile&, const Parameters&, const Calculations&,
                               const QHash<QString, SplitBore>&);
} // namespace pf::ui
