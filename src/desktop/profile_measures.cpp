#include "profile_measures.h"
#include "core/model.h"
#include <QFontMetrics>
#include <algorithm>

namespace pf::ui
{
namespace
{
bool sameSize(const ProfileSize& a, const ProfileSize& b)
{
    return a.nominal == b.nominal && a.lower == b.lower && a.upper == b.upper && a.grade == b.grade;
}

QString widthCallout(int count, double width, bool rib)
{
    const int n = count % 100;
    const bool single = n % 10 == 1 && n != 11;
    const bool few = n % 10 >= 2 && n % 10 <= 4 && (n < 12 || n > 14);
    const auto noun = rib ? (single ? "поясок" : few ? "пояска" : "поясков")
                          : (single ? "канавка" : few ? "канавки" : "канавок");
    return QStringLiteral("%1 %2 по %3").arg(count).arg(QString::fromUtf8(noun), localized(width));
}

// A groove interrupts a common cylindrical surface. The two sides of a
// raised collar are not a common cylinder, even if their diameters match.
void collectGroups(const QVector<Land>& lands, bool bore, const QString& derived, MeasureGroups& shared,
                   QVector<SectionDimension>& spans, QHash<QString, QString>& widths)
{
    const auto level = [&](qsizetype i) {
        return (bore ? -1 : 1) * lands[i].diameter.nominal;
    };
    const auto recessed = [&](qsizetype i) {
        return i > 0 && i + 1 < lands.size() && level(i - 1) == level(i + 1) && level(i) < level(i - 1);
    };
    const auto plain = [&](qsizetype i) {
        return !lands[i - 1].backChamfer.present() && !lands[i].frontChamfer.present() &&
               !lands[i].backChamfer.present() && !lands[i + 1].frontChamfer.present();
    };
    QVector<double> edges{0.};
    for (const auto& land : lands)
        edges.append(edges.back() - land.length.nominal);
    for (qsizetype i = 1; i + 1 < lands.size(); ++i)
    {
        if (!recessed(i))
            continue;
        qsizetype end = i;
        while (recessed(end + 2))
            end += 2;
        // A single valley between two separate crests leaves both crests independently dimensioned.
        if (i == end && i > 1 && i + 2 < lands.size() && level(i - 2) < level(i - 1) && level(i + 2) < level(i + 1))
            continue;
        // Treat each dimension independently. A different fit on one
        // groove must not separate equal widths or equal pitches.
        const auto groupDiameters = [&](qsizetype first, qsizetype limit, bool groove) {
            while (first <= limit)
            {
                auto next = first + 2, widest = first;
                while (next <= limit && sameSize(lands[first].diameter, lands[next].diameter) &&
                       (!groove || (plain(first) && plain(next))))
                {
                    if (lands[next].length.nominal > lands[widest].length.nominal)
                        widest = next;
                    next += 2;
                }
                for (auto k = first; k < next; k += 2)
                    if (k != widest)
                        shared.diameters.insert(lands[k].id, lands[widest].id);
                first = next;
            }
        };
        groupDiameters(i - 1, end + 1, false);
        groupDiameters(i, end, true);

        // Equal groove widths and equal gaps are independent. Changing a
        // single width breaks the pitch, but need not repeat all the gaps.
        bool uniformWidths = true;
        for (auto first = i; first <= end;)
        {
            const auto& slot = lands[first];
            auto last = first;
            while (last + 2 <= end && slot.id != derived && lands[last + 2].id != derived &&
                   plain(first) && plain(last + 2) && sameSize(slot.length, lands[last + 2].length))
            {
                last += 2;
                shared.lengths.insert(lands[last].id, slot.id);
            }
            if (last > first)
                widths.insert(slot.id, widthCallout(int((last - first) / 2 + 1), slot.length.nominal, false));
            uniformWidths &= first == i && last == end;
            first = last + 2;
        }
        const int intervals = int((end - i) / 2);
        if (intervals > 1)
        {
            const auto& gap = lands[i + 1];
            bool uniformGaps = plain(i);
            for (auto k = i + 2; k <= end; k += 2)
                uniformGaps &= plain(k) && sameSize(lands[k - 1].length, gap.length);
            if (uniformGaps)
            {
                const auto& rib = gap.id == derived ? lands[i + 3] : gap;
                for (auto k = i + 1; k < end; k += 2)
                    if (lands[k].id != rib.id && lands[k].id != derived)
                        shared.lengths.insert(lands[k].id, rib.id);
                if (uniformWidths)
                {
                    // N grooves give N-1 intervals. The end land is independent.
                    const double y = (bore ? -1 : 1) * gap.diameter.nominal / 2;
                    const double pitch = roundTo(lands[i].length.nominal + gap.length.nominal);
                    const auto text = QStringLiteral("%1×%2 = %3*").arg(intervals)
                        .arg(localized(pitch), localized(edges[i] - edges[end]));
                    spans.append({{}, SectionMeasure::Pitch, {edges[i], y}, {edges[end], y}, pitch, 0, 0, true, text});
                }
                else
                    widths.insert(rib.id, widthCallout(intervals, rib.length.nominal, true));
            }
        }
        i = end;
    }
}
} // namespace

QVector<SectionDimension> profileMeasures(const TurningProfile& profile, MeasureGroups& shared, bool individual)
{
    QVector<SectionDimension> result;
    shared = {};
    QHash<QString, QString> widths;
    constexpr double direction = -1;
    const auto add = [&](const QString& id, SectionMeasure kind,
                         QPointF a, QPointF b, const ProfileSize& size)
    {
        const bool diameter = kind == SectionMeasure::OuterDiameter || kind == SectionMeasure::BoreDiameter;
        result.append({id, kind, a, b, size.nominal, size.lower, size.upper,
                       shared.displayed(id, diameter) == id, diameter ? QString{} : widths.value(id)});
    };
    for (const auto* chain : {&profile.outer, &profile.inner})
    {
        const bool bore = chain == &profile.inner;
        const auto derived = bore && profile.derivedBoreIndex() >= 0 ? chain->at(profile.derivedBoreIndex()).id : QString{};
        if (!individual)
            collectGroups(*chain, bore, derived, shared, result, widths);
        double x = bore && profile.blind && profile.firstEndLeft ? direction * (profile.total() - profile.boreDepth()) : 0.;
        for (const auto& land : *chain)
        {
            const double next = x + direction * land.length.nominal;
            const double r = land.diameter.nominal / 2;
            const double surface = bore ? r : -r;
            const double frontR = &land == &chain->last() ? land.shoulderRadius : 0.;
            const double backR = &land == &chain->first() ? land.shoulderRadius : 0.;
            const bool rear = &land == &chain->last();
            const auto arc = land.boreArc.axial;
            add(land.id, bore ? SectionMeasure::BoreDiameter : SectionMeasure::OuterDiameter,
                {x - land.frontChamfer.axial - frontR - (rear ? arc : 0.), surface},
                {next + land.backChamfer.axial + backR + (rear ? 0. : arc), surface}, land.diameter);
            if (land.boreArc.present() && chain->size() == 2 && arc < land.length.nominal)
            {
                const double boreR = (rear ? chain->first() : chain->last()).diameter.nominal / 2;
                const QPointF junction(rear ? x : next, -boreR);
                const QPointF lip(rear ? x - arc : next + arc, -surface);
                const QPointF end(rear ? next : x, -surface - (rear ? land.backChamfer : land.frontChamfer).radial);
                add(land.id, SectionMeasure::BoreLength, rear ? junction : end, rear ? end : junction, land.length);
                add(land.id + "/boreArcAxial", SectionMeasure::BoreLength, rear ? junction : lip,
                    rear ? lip : junction, {arc});
            }
            else if (bore ? !profile.derivedBoreLength(land.id) : chain->size() > 1)
                add(land.id, bore ? SectionMeasure::BoreLength : SectionMeasure::OuterLength,
                    {x, -surface - land.frontChamfer.radial + frontR}, {next, -surface - land.backChamfer.radial + backR}, land.length);
            for (const bool front : {true, false})
            {
                const auto& bevel = front ? land.frontChamfer : land.backChamfer;
                if (!bevel.present())
                    continue;
                const double face = front ? x : next;
                const auto key = land.id + (front ? QStringLiteral("/frontChamfer") : QStringLiteral("/backChamfer"));
                result.append({key, SectionMeasure::Chamfer,
                               {face, -surface - bevel.radial},
                               {face + (front ? -bevel.axial : bevel.axial), -surface}, bevel.axial, 0, 0});
            }
            x = next;
        }
    }
    if (!shared.diameters.isEmpty())
    {
        QHash<QString, SectionDimension*> cylinders;
        for (auto& d : result)
            if (d.kind == SectionMeasure::OuterDiameter || d.kind == SectionMeasure::BoreDiameter)
                cylinders.insert(d.id, &d);
        // Only use the existing groups. Equal nominal diameters with different
        // fits, or separate shoulders across a collar, remain independent.
        for (const auto& [id, owner] : shared.diameters.asKeyValueRange())
        {
            auto& common = *cylinders.value(owner);
            const auto& member = *cylinders.value(id);
            common.sharedEnds = SectionDimension::Ends{std::min(common.witnessX(false), member.witnessX(false)),
                                                       std::max(common.witnessX(true), member.witnessX(true))};
        }
    }
    const auto& first = profile.outer.first();
    const auto& last = profile.outer.last();
    const bool single = profile.outer.size() == 1;
    add(single ? first.id : QStringLiteral("total"), SectionMeasure::TotalLength,
        {0, -first.diameter.nominal / 2 + first.frontChamfer.radial},
        {direction * profile.total(), -last.diameter.nominal / 2 + last.backChamfer.radial},
        single ? first.length : ProfileSize{profile.total()});
    return result;
}

QString surfaceDimensions(const TurningProfile& profile, const Land& land, bool showLimits)
{
    const auto value = [showLimits](const ProfileSize& size) {
        auto text = localized(size.nominal) + QStringLiteral(" мм");
        if (showLimits && (size.lower || size.upper))
            text += QStringLiteral(" (%1)").arg(toleranceText(size.lower, size.upper, DeviationLayout::Range));
        return text;
    };
    const auto quantity = profile.externalGroove(land.id) ? QStringLiteral("ширина") : QStringLiteral("длина");
    auto text = QStringLiteral("Ø%1 · %2 %3").arg(value(land.diameter), quantity, value(land.length));
    if (land.shoulderRadius > 0)
        text += QStringLiteral(" · R%1 мм").arg(localized(land.shoulderRadius));
    if (land.boreArc.present())
        text += QStringLiteral(" · R%1 мм, по Z %2 мм").arg(localized(land.boreArc.radius), localized(land.boreArc.axial));
    return text;
}

// Screen overview only. A single missing or different limit makes the
// entire class ineligible. Overall length, chamfers and pitch stay separate.
QVector<DimensionLabel> collectCommonLimits(QVector<SectionDimension>& measures, const QFontMetrics& font, QRectF header)
{
    QVector<DimensionLabel> notes;
    for (const bool diameter : {false, true})
    {
        const auto included = [diameter](const SectionDimension& d) {
            return diameter ? d.kind == SectionMeasure::OuterDiameter || d.kind == SectionMeasure::BoreDiameter
                            : d.kind == SectionMeasure::OuterLength || d.kind == SectionMeasure::BoreLength;
        };
        const auto first = std::find_if(measures.cbegin(), measures.cend(), included);
        if (first == measures.cend() || (!first->lower && !first->upper) ||
            std::count_if(first, measures.cend(), [&](const auto& d) { return d.visible && included(d); }) < 3 ||
            std::any_of(first, measures.cend(), [&](const auto& d) {
                return included(d) && (d.lower != first->lower || d.upper != first->upper);
            }))
            continue;
        auto label = measureDimensionLabel(font, 0, first->lower, first->upper, false, true);
        label.nominal = diameter ? QStringLiteral("Все Ø") : QStringLiteral("Длины участков");
        label.bounds.setWidth(label.bounds.width() + font.horizontalAdvance(label.nominal) - font.horizontalAdvance("0"));
        if (label.bounds.width() > header.width() || label.bounds.height() > header.height())
            continue;
        label.bounds.moveLeft(header.left());
        label.bounds.moveCenter({label.bounds.center().x(), header.center().y()});
        notes.append(label);
        header.setLeft(label.bounds.right() + font.height());
        for (auto& d : measures)
            if (included(d))
                d.lower = d.upper = 0;
    }
    return notes;
}
} // namespace pf::ui
