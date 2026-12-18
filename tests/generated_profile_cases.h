#pragma once
#include "core/turning_profile.h"
#include "desktop/profile_section.h"
#include "files/step_import.h"
#include <QApplication>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QtTest>
#include <random>

namespace generatedProfiles
{
inline pf::TurningProfile profile(quint32 seed, int variant)
{
    struct Recipe { int outer, inner, length, diameter; };
    static constexpr Recipe recipes[] = {
        {1, 1, 14, 122}, {4, 0, 40, 35}, {2, 1, 24, 45}, {5, 2, 13, 69},
        {2, 0, 17, 91}, {3, 3, 30, 55}, {1, 2, 53, 49}, {6, 0, 12, 72}
    };
    const auto recipe = recipes[variant];
    std::seed_seq sequence{seed, static_cast<quint32>(variant)};
    std::mt19937 random(sequence);
    const auto n = [&](int limit) { return int(random() % quint32(limit)); };
    pf::TurningProfile shape;
    for (int i = 0; i < recipe.outer; ++i)
    {
        const double diameter = recipe.diameter + i * 3 + (i % 2) * 12 + n(12) * .25;
        const double length = recipe.length + n(20) * .5;
        shape.outer.append({QString("external-%1").arg(i), {diameter}, {length}});
    }
    const double boreBase = recipe.outer == 1 ? recipe.diameter - 20 : 16;
    double start = 0;
    for (int i = 0; i < recipe.inner; ++i)
    {
        // Independent, quarter-millimetre shoulders. Both chains end at the same physical face.
        const double next = i + 1 == recipe.inner ? shape.total() :
            std::round(shape.total() * (i + 1) / recipe.inner * 4) / 4 + (n(9) - 4) * .25;
        const double diameter = boreBase + (i % 2 ? 0 : 6) + i * 2 + n(8) * .25;
        shape.inner.append({QString("bore-%1").arg(i), {diameter}, {next - start}});
        start = next;
    }
    shape.outer.first().frontChamfer = {.5 + n(4) * .25, .75};
    if (variant % 2)
        shape.outer.last().backChamfer = {1., 1.};
    if (!shape.inner.isEmpty())
        shape.inner.last().backChamfer = {.5, .5};
    if (variant % 3 == 0 && shape.outer.size() > 1)
        shape.outer[1].frontChamfer = {.75, .5};
    return shape;
}

inline bool sameChain(const QVector<pf::Land>& expected, const QVector<pf::Land>& result)
{
    if (expected.size() != result.size())
        return false;
    for (qsizetype i = 0; i < expected.size(); ++i)
    {
        const auto& a = expected[i];
        const auto& b = result[i];
        if (a.diameter.nominal != b.diameter.nominal || a.length.nominal != b.length.nominal ||
            a.frontChamfer.axial != b.frontChamfer.axial || a.frontChamfer.radial != b.frontChamfer.radial ||
            a.backChamfer.axial != b.backChamfer.axial || a.backChamfer.radial != b.backChamfer.radial)
            return false;
    }
    return true;
}

inline bool readableLabel(const pf::ui::ProfileSection& view, const QImage& page, const QString& id, bool diameter)
{
    const auto box = view.dimensionBounds(id, diameter);
    if (box.isEmpty() || !QRectF(view.rect()).contains(box))
        return false;
    const auto ratio = page.devicePixelRatio();
    const auto pixels = QRectF(box.topLeft() * ratio, box.size() * ratio).toAlignedRect().intersected(page.rect());
    int ink = 0;
    const int paper = qGray(page.pixel(0, 0));
    for (int y = pixels.top(); y <= pixels.bottom(); ++y)
        for (int x = pixels.left(); x <= pixels.right(); ++x)
            ink += std::abs(qGray(page.pixel(x, y)) - paper) > 65;
    return ink > 4;
}

inline void checkDrawing(quint32 seed, int variant)
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const auto path = directory.filePath("model.step");
    auto expected = profile(seed, variant);
    pf::Parameters source;
    pf::proposeRoute(expected, source);
    source.set("turning", expected.json());
    pf::exportStep(source, path);
    const auto imported = pf::importStep(path);
    auto physical = pf::profileOf(imported);
    if (!sameChain(expected.outer, physical.outer) || !sameChain(expected.inner, physical.inner))
        expected.reverseGeometry();
    for (int side = 0; side < 2; ++side)
    {
        if (side)
        {
            expected.reverseGeometry();
            physical.changeFirstEnd(imported);
        }
        QVERIFY(sameChain(expected.outer, physical.outer));
        QVERIFY(sameChain(expected.inner, physical.inner));
        pf::ui::ProfileSection drawing;
        drawing.resize(1040, 720);
        drawing.showProfile(physical);
        const auto page = drawing.grab().toImage();
        const auto overall = physical.outer.size() == 1 ? physical.outer.front().id : QStringLiteral("total");
        QVERIFY(readableLabel(drawing, page, overall, false));
        const auto full = drawing.dimensionLine(overall, false);
        const auto first = drawing.projectPoint(0, 0), last = drawing.projectPoint(-expected.total(), 0);
        QVERIFY(std::abs(full.x1() - first.x()) < .05 && std::abs(full.x2() - last.x()) < .05);
        for (const auto* chain : {&physical.outer, &physical.inner})
        {
            double from = 0;
            const bool inside = chain == &physical.inner;
            for (const auto& land : *chain)
            {
                const double to = from - land.length.nominal, r = land.diameter.nominal / 2;
                QVERIFY2(readableLabel(drawing, page, land.id, true), qPrintable(land.id));
                const auto diameter = drawing.dimensionLine(land.id, true);
                const auto top = drawing.projectPoint(from, r), bottom = drawing.projectPoint(from, -r);
                QVERIFY(std::abs(std::min(diameter.y1(), diameter.y2()) - top.y()) < .05);
                QVERIFY(std::abs(std::max(diameter.y1(), diameter.y2()) - bottom.y()) < .05);
                if (!physical.inner.isEmpty())
                    QVERIFY(diameter.x1() < last.x() || diameter.x1() > first.x());
                if (!(inside && physical.derivedBoreLength(land.id)))
                {
                    QVERIFY2(readableLabel(drawing, page, land.id, false), qPrintable(land.id));
                    const auto length = drawing.dimensionLine(land.id, false);
                    QVERIFY(std::abs(length.x1() - top.x()) < .05);
                    QVERIFY(std::abs(length.x2() - drawing.projectPoint(to, 0).x()) < .05);
                }
                for (bool front : {true, false})
                    if ((front ? land.frontChamfer : land.backChamfer).present())
                    {
                        const auto id = land.id + (front ? "/frontChamfer" : "/backChamfer");
                        QVERIFY2(readableLabel(drawing, page, id, false), qPrintable(id));
                    }
                from = to;
            }
        }
    }
}

inline pf::TurningProfile ribbedRoller()
{
    pf::TurningProfile profile;
    profile.outer = {{"base", {91}, {37}}};
    for (int i = 1; i <= 5; ++i)
    {
        profile.outer.append({QString("slot%1").arg(i), {78}, {3.5}});
        profile.outer.append({QString("rib%1").arg(i), {91}, {3}});
    }
    profile.outer.append({"shoulder", {97}, {35}});
    profile.inner = {{"bore", {54}, {profile.total()}}};
    return profile;
}

inline void narrowGrooveDiameter()
{
    using namespace pf::ui;
    pf::TurningProfile profile;
    profile.outer = {{"nose", {60.}, {28.}}};
    for (int i = 1; i <= 12; ++i)
    {
        profile.outer.append({QString("groove%1").arg(i), {52.}, {1.25}});
        profile.outer.append({QString("land%1").arg(i), {60.}, {i == 12 ? 21. : 2.5}});
    }
    for (const bool reverse : {false, true})
    {
        if (reverse)
            profile.reverseGeometry();
        ProfileSection sheet;
        sheet.resize(470, 445);
        sheet.setToolbarSize({110, 40});
        sheet.showProfile(profile);
        QVERIFY(!sheet.grab().isNull());
        QVERIFY(sheet.selectionOnly());
        sheet.setSelection({"groove6"}, "groove6", true);
        sheet.grab();
        QVERIFY(!sheet.dimensionBounds("groove6", true).isEmpty());
        QVERIFY(sheet.dimensionBounds("nose", true).isEmpty());
        sheet.setSelection({});
        sheet.fitDimensions();
        sheet.grab();
        QVERIFY(!sheet.selectionOnly());
        const auto groove = sheet.dimensionBounds("groove6", true);
        const auto outside = sheet.dimensionBounds("nose", true);
        const auto axis = sheet.projectPoint(0, 0).y();
        QVERIFY(!groove.isEmpty() && !outside.isEmpty() && !groove.intersects(outside));
        QVERIFY(std::abs(groove.center().y() - axis) < .25);
        QVERIFY(std::abs(outside.center().y() - axis) < .25);
        const auto z = -profile.outer.first().length.nominal - 1.25 / 2;
        const auto line = sheet.dimensionLine("groove6", true);
        QVERIFY(QLineF(line.p1(), sheet.projectPoint(z, 26)).length() < .25);
        QVERIFY(QLineF(line.p2(), sheet.projectPoint(z, -26)).length() < .25);
    }
}

inline void repeatedGrooveCallouts()
{
    using namespace pf::ui;
    auto profile = ribbedRoller();
    MeasureGroups shared;
    const auto dimensions = profileMeasures(profile, shared);
    QCOMPARE(std::count_if(dimensions.cbegin(), dimensions.cend(), [](const auto& d) { return d.visible; }), 11);
    const auto pitch = std::find_if(dimensions.cbegin(), dimensions.cend(),
        [](const auto& d) { return d.kind == SectionMeasure::Pitch; });
    QVERIFY(pitch != dimensions.cend() && pitch->id.isEmpty());
    QCOMPARE(pitch->callout, "4×6,5 = 26*");
    QCOMPARE(pitch->nominal, 6.5);
    QCOMPARE(pitch->first.x() - pitch->last.x(), 26.);
    QCOMPARE(shared.displayed("rib5", false), "rib5"); // The end land is not one of the four gaps.
    QCOMPARE(shared.displayed("rib4", false), "rib1");
    QCOMPARE(shared.displayed("rib5", true), "base");
    QCOMPARE(shared.displayed("slot4", false), "slot1");
    QCOMPARE(shared.displayed("slot4", true), "slot1");

    ProfileSection sheet;
    sheet.resize(470, 445);
    sheet.showProfile(profile);
    QSignalSpy edit(&sheet, &ProfileSection::dimensionRequested);
    for (const bool diameter : {false, true})
    {
        sheet.setSelection({"slot4"}, "slot4", diameter);
        QVERIFY(!sheet.grab().isNull());
        const auto group = sheet.dimensionBounds("slot1", diameter);
        QVERIFY(!group.isEmpty() && QRectF(sheet.rect()).contains(group));
        QCOMPARE(sheet.dimensionBounds("slot4", diameter), group);
        QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, group.center().toPoint());
        QCOMPARE(edit.takeFirst(), QVariantList({"slot4", diameter}));
        sheet.setSelection({});
        QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, group.center().toPoint());
        QCOMPARE(edit.takeFirst(), QVariantList({"slot1", diameter}));
    }
    const auto datum = sheet.projectPoint(0, 0);
    auto different = profile;
    different.outer[5].diameter.lower = -.019;
    sheet.showProfile(different);
    QVERIFY(!sheet.grab().isNull());
    QCOMPARE(sheet.projectPoint(0, 0), datum);
    QVERIFY(sheet.dimensionBounds("slot3", true) != sheet.dimensionBounds("slot1", true));
    profileMeasures(different, shared);
    QCOMPARE(shared.displayed("slot3", false), "slot1");
    QCOMPARE(shared.displayed("slot5", true), "slot4");
    const auto special = sheet.dimensionLine("slot3", true);
    QVERIFY(special.x1() < sheet.projectPoint(-50., 0).x() && special.x1() > sheet.projectPoint(-53.5, 0).x());

    auto uneven = profile;
    uneven.outer[4].length.nominal = 4;
    const auto irregular = profileMeasures(uneven, shared);
    QVERIFY(std::none_of(irregular.cbegin(), irregular.cend(), [](const auto& d) { return d.kind == SectionMeasure::Pitch; }));
    QCOMPARE(shared.displayed("slot4", false), "slot1");
    QCOMPARE(shared.displayed("rib4", false), "rib4");
    uneven = profile;
    uneven.outer[5].length.nominal = 4.125;
    uneven.resolveSizes();
    const auto varied = profileMeasures(uneven, shared);
    QVERIFY(std::none_of(varied.cbegin(), varied.cend(), [](const auto& d) { return d.kind == SectionMeasure::Pitch; }));
    QCOMPARE(shared.displayed("rib4", false), "rib1");
    QCOMPARE(shared.displayed("slot3", false), "slot3");
    QCOMPARE(shared.displayed("slot5", false), "slot4");
    QVERIFY(std::any_of(varied.cbegin(), varied.cend(), [](const auto& d) {
        return d.id == "rib1" && d.callout == "4 пояска по 3" && d.visible;
    }));
    uneven = profile;
    uneven.outer[3].frontChamfer = {.5, .5};
    uneven.outer[7].length.grade = "IT6";
    profileMeasures(uneven, shared);
    QCOMPARE(shared.displayed("slot2", false), "slot2");
    QCOMPARE(shared.displayed("slot4", false), "slot4");

    // Match recesses on an inner cylinder in the opposite radial direction.
    profile.inner = profile.outer;
    for (auto& land : profile.inner)
        land.diameter.nominal = 140 - land.diameter.nominal;
    profile.outer = {{"shell", {100}, {104.5}}};
    profile.derivedBoreId = "rib1";
    profileMeasures(profile, shared);
    QCOMPARE(shared.displayed("slot4", false), "slot1");
    QCOMPARE(shared.displayed("rib4", false), "rib2");
    QVERIFY(!shared.lengths.contains("rib1"));
    profile.inner.clear();
    profile.outer = {{"first", {30}, {10}}, {"collar", {40}, {5}}, {"last", {30}, {15}}};
    profileMeasures(profile, shared);
    QVERIFY(shared.empty());
    profile.outer = {{"left", {40}, {10}}, {"groove", {30}, {5}}, {"right", {40}, {15}}};
    profileMeasures(profile, shared);
    QCOMPARE(shared.displayed("left", true), "right");
    profile.outer.prepend({"front", {36}, {8}});
    profile.outer.append({"back", {32}, {10}});
    profileMeasures(profile, shared);
    QVERIFY(shared.empty());
}
inline void commonLimitsOnlyForIdenticalValues()
{
    using namespace pf::ui;
    pf::TurningProfile profile;
    profile.outer = {{"a", {58}, {55}}, {"b", {51}, {24}}, {"c", {43}, {17}}};
    for (auto& land : profile.outer)
    {
        land.diameter.lower = -.019;
        land.length.lower = -.035;
        land.length.upper = .035;
    }
    MeasureGroups shared;
    const QFontMetrics fm(QApplication::font());
    const QRectF room(0, 0, 650, 48);
    auto values = profileMeasures(profile, shared);
    QVERIFY(collectCommonLimits(values, fm, {0, 0, 20, 48}).isEmpty());
    const auto both = collectCommonLimits(values, fm, room);
    QCOMPARE(both.size(), 2);
    QVERIFY(room.contains(both[0].bounds) && room.contains(both[1].bounds));
    QVERIFY(!both[0].bounds.intersects(both[1].bounds));
    QCOMPARE(both[0].upper, .035);
    QCOMPARE(both[1].lower, -.019);
    for (auto exception : {0., -.018})
    {
        profile.outer[1].diameter.lower = exception;
        values = profileMeasures(profile, shared);
        QCOMPARE(collectCommonLimits(values, fm, room).size(), 1);
        for (const auto& d : values)
            QCOMPARE(d.lower, d.kind == SectionMeasure::OuterDiameter ? profile.land(d.id)->diameter.lower : 0.);
    }
}

inline void checkIndividualGrooves()
{
    using namespace pf::ui;
    auto roller = ribbedRoller();
    ProfileSection sheet;
    sheet.resize(470, 445);
    sheet.setToolbarSize({110, 40});
    sheet.showProfile(roller);
    sheet.grab();
    const auto datum = sheet.projectPoint(0, 0), end = sheet.projectPoint(-roller.total(), 0);
    // Break the pattern without changing the solid. A shared nominal alone
    // must not give independent fits a single editable target.
    int n = 0;
    for (auto& land : roller.outer)
    {
        land.diameter.lower = -.001 * ++n;
        land.length.upper = .001 * n;
    }
    sheet.showProfile(roller);
    sheet.grab();
    QSignalSpy opened(&sheet, &ProfileSection::dimensionRequested);
    for (const int index : {3, 5, 2, 1, 4})
    {
        const auto id = QString("slot%1").arg(index);
        const auto point = sheet.projectPoint(-37 - (index - 1) * 6.5 - 1.75, 36.);
        QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, point.toPoint());
        sheet.grab();
        QVERIFY(sheet.selectionOnly());
        QCOMPARE(opened.size(), 1);
        const auto chosen = opened.takeFirst();
        QCOMPARE(chosen.first().toString(), id);
        QVERIFY(!sheet.dimensionBounds(id, chosen.last().toBool()).isEmpty());
        QVERIFY(sheet.dimensionBounds(id, !chosen.last().toBool()).isEmpty());
        QCOMPARE(sheet.projectPoint(0, 0), datum);
        QCOMPARE(sheet.projectPoint(-roller.total(), 0), end);
        for (const bool diameter : {false, true})
        {
            sheet.setSelection({id}, id, diameter);
            sheet.grab();
            QCOMPARE(sheet.projectPoint(0, 0), datum);
            QCOMPARE(sheet.projectPoint(-roller.total(), 0), end);
            QVERIFY(sheet.dimensionBounds(id, !diameter).isEmpty());
            const auto box = sheet.dimensionBounds(id, diameter);
            QVERIFY(!box.isEmpty() && QRectF(sheet.rect()).contains(box));
            // Crossing an adjacent groove on the way to the number must
            // not move the label away from the mouse.
            const auto other = sheet.projectPoint(-44., 36.);
            QMouseEvent motion(QEvent::MouseMove, other, sheet.mapToGlobal(other), Qt::NoButton,
                               Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(&sheet, &motion);
            sheet.grab();
            QCOMPARE(sheet.dimensionBounds(id, diameter), box);
            QTest::mouseClick(&sheet, Qt::LeftButton, Qt::NoModifier, box.center().toPoint());
            QCOMPARE(opened.size(), 1);
            QCOMPARE(opened.takeFirst(), QVariantList({id, diameter}));
        }
    }
    sheet.setSelection({"slot5"}, "slot5", false);
    sheet.grab();
    QVERIFY(!sheet.dimensionBounds("slot5", false).isEmpty());
    sheet.fitDimensions();
    sheet.grab();
    for (const auto& land : roller.outer)
        for (const bool diameter : {false, true})
        {
            const auto box = sheet.dimensionBounds(land.id, diameter);
            QVERIFY(!box.isEmpty() && QRectF(sheet.rect()).contains(box));
        }
}
} // namespace generatedProfiles
