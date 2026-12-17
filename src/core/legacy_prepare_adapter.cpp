#include "legacy_prepare_adapter.h"
#include "card_additions.h"
#include "legacy_numeric_adapter.h"
#include "tooling.h"
#include <QRegularExpression>
#include <stdexcept>

namespace pf
{
namespace
{
using Key = compute::LegacyNumericKey;

const QVector<Dimension>& legacyDimensions()
{
    // Match both field identity and traversal order so diagnostics and the native
    // request slots cannot drift apart if the Qt resource changes.
    static const bool checked = []
    {
        const auto& qt = dimensions();
        const auto& native = compute::legacyToleranceDimensions();
        const auto& rules = compute::legacyNumericRules();
        const auto key = [&](Key id)
        {
            const auto name = rules[static_cast<std::size_t>(id)].key;
            return QString::fromLatin1(name.data(), static_cast<qsizetype>(name.size()));
        };
        if (qt.size() != static_cast<qsizetype>(native.size()))
            throw std::logic_error("Legacy tolerance dimensions and parameter schema disagree.");
        for (std::size_t i = 0; i < native.size(); ++i)
        {
            const auto& q = qt.at(static_cast<qsizetype>(i));
            const auto& n = native[i];
            if (q.nominal != key(n.nominal) || q.lower != key(n.lower) || q.upper != key(n.upper))
                throw std::logic_error("Legacy tolerance dimension order and parameter schema disagree.");
        }
        return true;
    }();
    (void)checked;
    return dimensions();
}

compute::LegacyToleranceRequest toleranceRequest(const QJsonValue& value)
{
    using Mode = compute::LegacyToleranceMode;
    using Position = compute::TolerancePosition;
    if (!value.isString())
        return {Mode::Malformed}; // Different diagnostic from a bad designation string.
    const auto text = value.toString();
    if (text.isEmpty())
        return {Mode::Explicit};
    if (text == "m")
        return {Mode::Medium}; // Allowed on body diameter and flange width only in Compute.

    // Same QString-based, case-sensitive spelling as deviations().
    static const QRegularExpression pattern("^(H|h|JS|js|IT)([6-9]|1[0-6])$");
    const auto match = pattern.match(text);
    if (!match.hasMatch())
        return {Mode::Standard, Position::Standard, 0}; // Invalid text, not malformed JSON or manual mode.
    const auto token = match.captured(1);
    const auto position = token == "H" ? Position::Hole
                          : token == "h" ? Position::Shaft
                          : token == "JS" ? Position::SymmetricHole
                          : token == "js" ? Position::SymmetricShaft
                                          : Position::Standard;
    return {Mode::Standard, position, match.captured(2).toInt()};
}

std::optional<std::string> surfaceAlias(const QJsonObject& names, const char* surface)
{
    const auto value = names.value(surface);
    return value.isString() ? std::optional(value.toString().toStdString()) : std::nullopt;
}

} // namespace

compute::RawLegacySleeve makeRawLegacyInput(const Parameters& p)
{
    compute::RawLegacySleeve request;
    request.numeric = legacyNumericInput(p);
    const auto& raw = p.json();
    const auto& dimensions = legacyDimensions();
    for (std::size_t i = 0; i < request.tolerance.size(); ++i)
        request.tolerance[i] = toleranceRequest(raw.value(dimensions.at(static_cast<qsizetype>(i)).designation));

    request.controller = p.s("controller").toStdString();
    request.outerTool = p.s("outerTool").toStdString();
    request.bodyTool = p.s("bodyTool").toStdString();
    request.boringTool = p.s("boringTool").toStdString();

    request.toolNames = legacyToolNameChecks(p);
    if (request.boringTool == compute::LegacyCustomToolId)
        request.customBoringName = p.s("customBoringName").toStdString();

    request.firstSetupId = operationNumber(p, "010").toStdString();
    request.secondSetupId = operationNumber(p, "020").toStdString();
    request.autoStockDiameter = p.b("autoStockDiameter");
    request.autoStockBore = p.b("autoStockBore");
    request.autoBlankOverhang = p.b("autoBlankOverhang");
    request.autoBlankLength = p.b("autoBlankLength");
    const auto simulation = raw.value("simulationBlank");
    request.simulationBlank = simulation.isBool() ? std::optional(simulation.toBool()) : std::nullopt;

    const auto names = raw.value("surfaceNames").toObject();
    request.labels = {surfaceAlias(names, "flangeDiameter"), surfaceAlias(names, "bodyDiameter"),
                      surfaceAlias(names, "boreDiameter"), surfaceAlias(names, "counterboreDiameter"),
                      surfaceAlias(names, "face.left")};
    return request;
}

Parameters materializeLegacyParameters(const Parameters& original, const compute::LegacyPreparation& prepared)
{
    if (!prepared.ok())
        throw std::logic_error("Cannot materialize an unsuccessful legacy preparation.");

    auto p = original;
    const auto& resolved = prepared.normalized;
    const auto& dimensions = legacyDimensions();
    const auto& layout = compute::legacyToleranceDimensions();
    for (std::size_t i = 0; i < layout.size(); ++i)
    {
        const auto& q = dimensions.at(static_cast<qsizetype>(i));
        const auto grade = original.s(q.designation);
        if (grade.isEmpty())
            continue;
        p.set(q.lower, resolved.get(layout[i].lower));
        p.set(q.upper, resolved.get(layout[i].upper));
        if (grade == "m")
            p.set(q.designation, QStringLiteral(""));
    }

    // All relevant raw and resolved values passed readiness, so the old usable
    // guards succeeded. Preserve the original auto flags and untouched fields.
    p.set("blankLength", resolved.get(Key::blankLength));
    p.set("blankOverhang", resolved.get(Key::blankOverhang));
    if (original.b("autoStockDiameter"))
        p.set("stockDiameter", resolved.get(Key::stockDiameter));
    if (original.b("autoStockBore"))
        p.set("stockBore", resolved.get(Key::stockBore));
    return p;
}
} // namespace pf
