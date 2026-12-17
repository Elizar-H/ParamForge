#include "model.h"
#include "compute/numerics.h"
#include "compute/wire_number.h"
#include "tolerances.h"
#include <QFile>
#include <QJsonDocument>
#include <cmath>
#include <limits>
#include <stdexcept>

static void initializeResources()
{
    Q_INIT_RESOURCE(resources);
}

namespace pf
{
QString Transition::sleeveSurface() const
{
    if (kind == "face")
        return "face.left";
    if (kind == "body")
        return "bodyDiameter";
    if (kind == "outer")
        return "flangeDiameter";
    return templateRow == "010.07" || templateRow == "010.08" ? "counterboreDiameter" : "boreDiameter";
}
QString sleeveDimensionLabel(const Parameters& p, const QString& key)
{
    const auto& label = field(key).label;
    const auto surface = key == "flangeWidth" ? QString("flangeDiameter")
                       : key == "counterboreDepth" ? QString("counterboreDiameter") : key;
    const auto name = p.json().value("surfaceNames").toObject().value(surface).toString();
    if (name.isEmpty())
        return label;
    return QString("%1 «%2» %3").arg(label.section(' ', 0, 0), name, label.section(' ', -1));
}

const QJsonObject& schema()
{
    static const auto data = []
    {
        initializeResources();
        QFile file(":/paramforge/schema.json");
        if (!file.open(QIODevice::ReadOnly))
            throw std::runtime_error("Parameter schema is missing");
        return QJsonDocument::fromJson(file.readAll()).object();
    }();
    return data;
}
QString number(double value, int decimals)
{
    if (decimals >= 0 && decimals <= compute::MaxWireDecimals)
        return QString::fromStdString(compute::number(value, decimals));

    // Preserve the Qt adapter's uncommon explicit precisions, including shortest.
    if (value == 0)
        return "0";
    auto result = QString::number(value, 'f', decimals);
    if (result.contains('.'))
    {
        while (result.endsWith('0'))
            result.chop(1);
        if (result.endsWith('.'))
            result.chop(1);
    }
    return result == "-0" ? "0" : result;
}
QString localized(double value, int decimals)
{
    return number(value, decimals).replace('.', ',');
}
double roundTo(double value, int decimals)
{
    return compute::roundTo(value, decimals);
}
qint64 dimensionTicks(double value)
{
    return compute::dimensionTicks(value);
}
double roundedDimensionSum(std::initializer_list<double> terms)
{
    return compute::roundedDimensionSum(terms);
}
double target(double nominal, double lower, double upper)
{
    return compute::target(nominal, lower, upper);
}
const QVector<Field>& fields()
{
    static const auto result = []
    {
        QVector<Field> list;
        for (const auto& item : schema()["fields"].toArray())
        {
            const auto f = item.toObject();
            list.append({f["key"].toString(), f["label"].toString(), f["unit"].toString(),
                         f["note"].toString(), f["min"].toDouble(), f["max"].toDouble()});
        }
        return list;
    }();
    return result;
}
const QVector<Dimension>& dimensions()
{
    static const auto result = []
    {
        QVector<Dimension> list;
        for (const auto& item : schema()["dimensions"].toArray())
        {
            const auto d = item.toObject();
            QStringList positions;
            for (const auto& p : d["positions"].toArray())
                positions.append(p.toString());
            list.append({d["key"].toString(), d["nominal"].toString(), d["lower"].toString(), d["upper"].toString(),
                         d["designation"].toString(), positions});
        }
        return list;
    }();
    return result;
}
const Field& field(const QString& key)
{
    for (const auto& f : fields())
        if (f.key == key)
            return f;
    throw std::invalid_argument("Unknown numeric parameter");
}
const Dimension& dimension(const QString& key)
{
    for (const auto& d : dimensions())
        if (d.key == key)
            return d;
    throw std::invalid_argument("Unknown dimension");
}
Parameters::Parameters() : values(schema()["defaults"].toObject()) {}
Parameters::Parameters(const QJsonObject& overrides) : Parameters()
{
    for (auto i = overrides.begin(); i != overrides.end(); ++i)
        values.insert(i.key(), i.value());
    if (!overrides.contains("bodyToolNumber"))
        for (int i = 0; i < 99; ++i)
        {
            const int candidate = (i + 2) % 99 + 1;
            if (candidate != n("outerToolNumber") && candidate != n("boringToolNumber"))
            {
                set("bodyToolNumber", candidate);
                break;
            }
        }
    for (const auto& d : dimensions())
        if ((d.key == "bodyDiameter" || d.key == "flangeWidth") && s(d.designation) == "m")
        {
            const auto nominal = n(d.nominal);
            if (!std::isfinite(nominal) || nominal < .5 || nominal > 400)
                continue;
            const auto [lower, upper] = deviations(d, nominal, "m");
            set(d.lower, lower);
            set(d.upper, upper);
            set(d.designation, "");
        }
}
double Parameters::n(const QString& key) const
{
    const auto value = values.value(key);
    return value.isDouble() ? value.toDouble() : std::numeric_limits<double>::quiet_NaN();
}
QString Parameters::s(const QString& key) const
{
    return values.value(key).toString();
}
QString stockAutoFlag(const QString& field)
{
    if (field == "stockDiameter") return "autoStockDiameter";
    if (field == "stockBore") return "autoStockBore";
    if (field == "blankLength") return "autoBlankLength";
    if (field == "blankOverhang") return "autoBlankOverhang";
    return {};
}
bool Parameters::b(const QString& key) const
{
    if (key == "autoStockDiameter" || key == "autoStockBore")
        return values.value(key).toBool(values.value("autoStock").toBool());
    if (key == "autoStock")
        return b("autoStockDiameter") && b("autoStockBore");
    return values.value(key).toBool();
}
void Parameters::set(const QString& key, const QJsonValue& value)
{
    if (key == "autoStock")
    {
        values.remove("autoStockDiameter");
        values.remove("autoStockBore");
    }
    values.insert(key, value);
    if ((key == "autoStockDiameter" || key == "autoStockBore") && b("autoStockDiameter") == b("autoStockBore"))
        set("autoStock", b("autoStockDiameter"));
}
QJsonObject Calculations::json() const
{
    return {{"stockLength", stockLength},
            {"cutLength", cutLength},
            {"clearOut", clearOut},
            {"clearIn", clearIn},
            {"boreEntryDiameter", boreEntryDiameter},
            {"drillDepth", drillDepth},
            {"totalCutMinutes", totalCutMinutes},
            {"targetBoreDiameter", targetBoreDiameter},
            {"targetCounterboreDiameter", targetCounterboreDiameter},
            {"targetFlangeDiameter", targetFlangeDiameter},
            {"targetLength", targetLength},
            {"targetCounterboreDepth", targetCounterboreDepth},
            {"cutoffWidth", cutoffWidth},
            {"partingFrontZ", partingFrontZ},
            {"partingBackZ", partingBackZ},
            {"jawsFrontZ", jawsFrontZ},
            {"rawStockLength", rawStockLength},
            {"stockOverhang", stockOverhang},
            {"gripLength", gripLength},
            {"chuckClearance", chuckClearance},
            {"secondClampStart", secondClampStart},
            {"secondClampEnd", secondClampEnd},
            {"softJawPocketDiameter", softJawPocketDiameter},
            {"softJawPocketDepth", softJawPocketDepth},
            {"targetBodyDiameter", targetBodyDiameter},
            {"targetFlangeWidth", targetFlangeWidth}};
}
double Transition::actualMaximumDepth() const
{
    const bool facing = kind == "face";
    double maximum = 0, previous = facing ? zStart : startDiameter;
    for (auto current : passes)
    {
        maximum = std::max(maximum, std::abs(current - previous));
        previous = current;
    }
    return roundTo(facing ? maximum : maximum / 2, 4);
}
} // namespace pf
