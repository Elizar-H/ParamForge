#include "tooling.h"
#include "legacy_numeric_adapter.h"
#include "compute/legacy_tooling.h"
#include <algorithm>
#include <stdexcept>

namespace pf
{
namespace
{
QString text(std::string_view value)
{
    return QString::fromUtf8(value.data(), static_cast<qsizetype>(value.size()));
}

BoringTool desktopBoringTool(const compute::LegacyBoringTool& tool, const QString& customName = {})
{
    return {text(tool.id), tool.holder == compute::LegacyBoringHolder::Custom ? customName : text(tool.catalogName),
            tool.diameter, tool.minBore, tool.offset, tool.length, tool.minOverhang, tool.maxOverhang};
}

bool printable(const QString& value)
{
    return std::ranges::all_of(value, [](QChar ch) { return ch.isPrint(); });
}

QString numericField(const compute::LegacyToolIssue& issue)
{
    return text(compute::legacyNumericRules()[static_cast<std::size_t>(issue.field.value())].key);
}

Error desktopIssue(const compute::LegacyToolIssue& issue, const std::optional<BoringTool>& selected)
{
    using Issue = compute::LegacyToolIssueKind;
    switch (issue.kind)
    {
    case Issue::UnknownBoringTool:
        return {"boringTool", "Неизвестная расточная оправка."};
    case Issue::UnknownOuterTool:
        return {"outerTool", "Неизвестный наружный резец."};
    case Issue::UnknownBodyTool:
        return {"bodyTool", "Неизвестный обратный наружный резец."};
    case Issue::CustomOuterName:
        return {"customOuterName", "Введите название резца в одну строку, до 35 знаков."};
    case Issue::CustomBodyName:
        return {"customBodyName", "Введите название резца в одну строку, до 35 знаков."};
    case Issue::ToolNumberRange:
    case Issue::CorrectorNumberRange:
        return {numericField(issue),
                QString(issue.kind == Issue::CorrectorNumberRange ? "Номер корректора" : "Номер инструмента") +
                    " должен быть целым числом от 1 до " + QString::number(static_cast<int>(issue.maximum)) + "."};
    case Issue::OuterBoringNumberCollision:
        return {numericField(issue), "Наружный резец и расточная оправка должны иметь разные номера T."};
    case Issue::BodyNumberCollision:
        return {numericField(issue),
                "Обратный резец, резец для буртика и расточная оправка должны иметь разные номера T."};
    case Issue::ToolDimensionRange:
        return {numericField(issue), "Размер инструмента должен быть положительным и не больше 1000 мм."};
    case Issue::CustomBoringNameLength:
        return {"customBoringName", "Введите название оправки длиной до 35 знаков."};
    case Issue::CustomBoringNamePrintable:
        return {"customBoringName", "Название оправки должно быть в одну строку."};
    case Issue::CustomBoringMinimumOpening:
        return {numericField(issue), "Минимальное отверстие должно быть не меньше диаметра оправки."};
    case Issue::CustomBoringOffset:
        return {numericField(issue),
                "При диаметре оправки " + localized(selected.value().diameter) + " мм и минимальном отверстии " +
                    localized(selected.value().minBore) + " мм вершина от оси должна быть " + localized(issue.minimum) +
                    "…" + localized(issue.maximum) + " мм. Сейчас " + localized(issue.actual) + " мм."};
    case Issue::BoringOverhang:
        return {numericField(issue), "Для " + selected.value().name + " вылет должен быть " +
                    localized(issue.minimum) + "…" + localized(issue.maximum) + " мм."};
    case Issue::BoringClamp:
        return {numericField(issue), "Длина зажима оправки должна быть не меньше " + localized(issue.minimum) +
                    " мм (4 диаметра)."};
    case Issue::BoringCombinedLength:
        return {numericField(issue),
                "Сумма вылета и зажима превышает длину оправки " + localized(issue.maximum) + " мм."};
    }
    throw std::logic_error("Неизвестная проверка настройки инструмента.");
}
} // namespace

QString turningToolName(const Parameters& p)
{
    return p.s("outerTool") == text(compute::LegacyCustomToolId) ? p.s("customOuterName")
                                                               : text(compute::LegacyOuterToolName);
}
QString bodyToolName(const Parameters& p)
{
    return p.s("bodyTool") == text(compute::LegacyCustomToolId) ? p.s("customBodyName")
                                                              : text(compute::LegacyBodyToolName);
}
const QVector<BoringTool>& boringTools()
{
    static const auto tools = []
    {
        const auto catalog = compute::legacyBoringCatalog();
        QVector<BoringTool> result;
        result.reserve(static_cast<qsizetype>(catalog.size()));
        for (const auto& tool : catalog)
            result.append(desktopBoringTool(tool));
        return result;
    }();
    return tools;
}
QString partingToolName(const Parameters& p)
{
    return p.n("cutoffWidth") == 3 ? text(compute::LegacyPartingToolWidth3Name)
                                   : "Отрезной инструмент под рез " + localized(p.n("cutoffWidth")) + " мм";
}
BoringTool boringTool(const Parameters& p)
{
    const auto id = p.s("boringTool").toStdString();
    const bool custom = id == compute::LegacyCustomToolId;
    const auto selected = compute::resolveLegacyBoringTool(id, custom ? legacyNumericInput(p)
                                                                      : compute::LegacyNumericInputs{});
    if (!selected)
        throw std::invalid_argument("Неизвестная расточная оправка.");
    return desktopBoringTool(*selected, custom ? p.s("customBoringName") : QString());
}
compute::LegacyToolNameChecks legacyToolNameChecks(const Parameters& p)
{
    const auto outer = p.s("outerTool").toStdString();
    const auto body = p.s("bodyTool").toStdString();
    const auto boring = p.s("boringTool").toStdString();
    compute::LegacyToolNameChecks out;
    const auto readName = [&](const char* key)
    {
        const auto name = p.s(key);
        return !name.trimmed().isEmpty() && name.size() <= 35 && printable(name);
    };
    if (outer == compute::LegacyCustomToolId)
        out.outerCustomAccepted = readName("customOuterName");
    if (body == compute::LegacyCustomToolId)
        out.bodyCustomAccepted = readName("customBodyName");
    const bool custom = boring == compute::LegacyCustomToolId;
    const auto name = custom ? p.s("customBoringName") : QString();
    if (custom)
    {
        out.boringLengthAccepted = !name.trimmed().isEmpty() && name.size() <= 35;
        out.boringPrintable = printable(name);
    }
    return out;
}

Error legacyToolIssue(const Parameters& p, const compute::LegacyToolIssue& issue)
{
    using Reason = compute::LegacyToolIssueKind;
    const auto selected = issue.kind == Reason::CustomBoringOffset || issue.kind == Reason::BoringOverhang ?
                          std::optional(boringTool(p)) : std::nullopt;
    return desktopIssue(issue, selected);
}

QVector<Error> validateToolSetup(const Parameters& p)
{
    const auto controller = p.s("controller").toStdString();
    const auto outer = p.s("outerTool").toStdString();
    const auto body = p.s("bodyTool").toStdString();
    const auto boring = p.s("boringTool").toStdString();
    const compute::LegacyToolInput input{controller, outer, body, boring, legacyToolNameChecks(p)};
    const auto name = boring == compute::LegacyCustomToolId ? p.s("customBoringName") : QString();
    const auto checked = compute::validateLegacyToolSetup(input, legacyNumericInput(p));
    const auto selected = checked.boringTool ? std::optional(desktopBoringTool(*checked.boringTool, name)) : std::nullopt;
    QVector<Error> errors;
    errors.reserve(static_cast<qsizetype>(checked.issues.size()));
    for (const auto& issue : checked.issues)
        errors.append(desktopIssue(issue, selected));
    return errors;
}
} // namespace pf
