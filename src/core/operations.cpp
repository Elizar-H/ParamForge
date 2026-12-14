#include "operations.h"
#include "tooling.h"

namespace pf
{
QString inspectionDescription(const Parameters& p, const Calculations& c)
{
    const QMap<QString, double> targets = {{"length", c.targetLength},
                                           {"flangeDiameter", c.targetFlangeDiameter},
                                           {"bodyDiameter", c.targetBodyDiameter},
                                           {"flangeWidth", c.targetFlangeWidth},
                                           {"boreDiameter", c.targetBoreDiameter},
                                           {"counterboreDiameter", c.targetCounterboreDiameter},
                                           {"counterboreDepth", c.targetCounterboreDepth}};
    QStringList text;
    for (const auto& d : dimensions())
    {
        const auto lo = p.n(d.lower), hi = p.n(d.upper);
        const auto designation = p.s(d.designation);
        text.append(field(d.nominal).label + ": " + localized(p.n(d.nominal)) +
                    (designation.isEmpty() ? QString() : " " + designation) + "; границы " +
                    localized(p.n(d.nominal) + lo) + "…" + localized(p.n(d.nominal) + hi) + " мм; цель " +
                    localized(targets.value(d.key)) + " мм");
    }
    return "Проверить: " + text.join("; ") + ".";
}
QString firstSetupClampingText(const Calculations& c)
{
    // Operation 010 starts after facing. Its prepared front face is at Z0.
    return "Вылет после подрезки " + localized(-c.jawsFrontZ) + " мм. Кулачки Z" + localized(c.jawsFrontZ) + " мм.";
}
QVector<Operation> operations(const Parameters& p, const Calculations& c)
{
    return {{"005", "Подготовка заготовки", "manual",
             "Принять полый полуфабрикат Ø" + localized(p.n("stockDiameter")) + " / Ø" + localized(p.n("stockBore")) +
                 " × " + localized(c.rawStockLength) + " мм. Снять передний припуск " +
                 localized(p.n("frontFacingAllowance")) + " мм до длины " + localized(c.stockLength) +
                 " мм. Подготовленный торец принять исходным. Способ получения сквозного отверстия — вне данного "
                 "процесса."},
            {"010", "Токарная с ЧПУ — первый установ", "nc",
             "Закрепить за наружную поверхность заготовки. " + firstSetupClampingText(c) +
                 " Участок внутри патрона " + localized(c.gripLength) + " мм. Осевой зазор " + localized(c.chuckClearance) +
                 " мм. G54: Z0 — подготовленный передний торец, X0 — ось вращения; X задаётся по диаметру. Обработать "
                 "буртик, тело, сквозное отверстие и внутреннюю ступень. Длина до отделения " +
                 localized(c.cutLength) + " мм, задний припуск " + localized(p.n("trimAllowance")) +
                 " мм. Буртик: " + turningToolName(p) + "; тело к буртику (+Z): " + bodyToolName(p) +
                 "; отверстия: " + boringTool(p).name +
                 ". Радиус вершины 0,4 мм; галтели "
                 "R≤0,5. Непрерывная СОЖ."},
            {"015", "Отрезка и ручная переустановка", "manual",
             "До запуска УП отделить деталь: отрезная полоса Z=" + localized(c.partingFrontZ) + "…" +
                 localized(c.partingBackZ) + " мм, ширина " + localized(c.cutoffWidth) +
                 " мм. Отрезка — отдельный ручной шаг, инструмент " + partingToolName(p) +
                 ". Перевернуть "
                 "деталь и закрепить в мягких кулачках за обработанное тело Ø" +
                 localized(c.targetBodyDiameter) + " мм. Контактный пояс " + localized(c.secondClampStart) + "…" +
                 localized(c.secondClampEnd) + " мм от первого торца; длина зажима 25 мм. Карман под буртик Ø" +
                 localized(c.softJawPocketDiameter) + " глубиной " + localized(c.softJawPocketDepth) +
                 " мм, упор по первому торцу."},
            {"020", "Токарная с ЧПУ — второй установ", "nc",
             "Заново задать G54: Z0 — окончательный задний торец; "
                 "исходный торец находится в Z+" +
                 localized(p.n("trimAllowance")) + " мм. УП снимает припуск до Z0, конечная длина " +
                 localized(c.targetLength) + " мм. Удалить заусенцы без изменения контролируемых размеров."},
            {"030", "Контроль", "manual", inspectionDescription(p, c)}};
}
QJsonObject projectJson(const Project& project)
{
    QJsonArray programs, operationsArray;
    for (const auto& p : project.programs)
    {
        QJsonArray transitions, moves, parsed;
        for (const auto& t : p.transitions)
        {
            QJsonArray passArray, blocks;
            for (auto v : t.passes)
                passArray.append(v);
            for (auto v : t.blocks)
                blocks.append(v);
            QJsonObject entry{{"id", t.id},
                              {"title", t.title},
                              {"tool", t.tool},
                              {"kind", t.kind},
                              {"diameter", t.diameter},
                              {"startDiameter", t.startDiameter},
                              {"rpm", t.rpm},
                              {"feed", t.feed},
                              {"depth", t.depth},
                              {"referenceDiameter", t.referenceDiameter},
                              {"finishing", t.finishing},
                              {"finishesShoulder", t.finishesShoulder},
                              {"passes", passArray},
                              {"blocks", blocks},
                              {"zStart", t.zStart},
                              {"zEnd", t.zEnd},
                              {"cutMinutes", t.cutMinutes}};
            if (!t.surface.isEmpty())
            {
                entry.insert("surface", t.surface);
                if (t.splitBore)
                    entry.insert("splitBore", true);
                if (t.endChamfer)
                    entry.insert("endChamfer", true);
                entry.insert("toolName", t.toolName);
                entry.insert("passCount", t.passCount());
                entry.insert("corrector", t.corrector);
            }
            transitions.append(entry);
        }
        for (const auto& m : p.moves)
            moves.append(QJsonObject{{"x", m.x},
                                     {"z", m.z},
                                     {"mode", m.mode},
                                     {"transition", m.transition},
                                     {"line", m.line},
                                     {"feed", m.feed ? QJsonValue(*m.feed) : QJsonValue(QJsonValue::Null)},
                                     {"rpm", m.rpm}});
        for (const auto& m : p.verification.moves)
            parsed.append(QJsonObject{{"x", m.x},
                                      {"z", m.z},
                                      {"mode", m.mode},
                                      {"line", m.line},
                                      {"physicalLine", m.physicalLine},
                                      {"tool", m.tool},
                                      {"feed", m.feed ? QJsonValue(*m.feed) : QJsonValue(QJsonValue::Null)},
                                      {"rpm", m.rpm ? QJsonValue(*m.rpm) : QJsonValue(QJsonValue::Null)}});
        programs.append(QJsonObject{{"setupId", p.setupId},
                                    {"name", p.name},
                                    {"fileName", p.fileName},
                                    {"nc", p.text},
                                    {"transitions", transitions},
                                    {"moves", moves},
                                    {"parsedMoves", parsed},
                                    {"cutMinutes", p.verification.cutMinutes},
                                    {"setup", QJsonObject{{"flipped", p.setup.flipped},
                                                          {"stockFrontZ", p.setup.stockFrontZ},
                                                          {"jawsFrontZ", p.setup.jawsFrontZ},
                                                          {"gripLength", p.setup.gripLength},
                                                          {"gripDiameter", p.setup.gripDiameter},
                                                          {"rearZ", p.setup.rearZ}}}});
    }
    for (const auto& o : project.operations)
        operationsArray.append(
            QJsonObject{{"code", o.code}, {"title", o.title}, {"kind", o.kind}, {"description", o.description}});
    return {{"id", project.id},
            {"ncRevision", project.ncRevision},
            {"version", Version},
            {"params", project.parameters.json()},
            {"calculations", project.calculations.json()},
            {"operations", operationsArray},
            {"programs", programs}};
}
} // namespace pf
