#include "card_additions.h"
#include "operations.h"
#include "turning_profile.h"
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace pf
{
QString CardAddition::key() const
{
    return (route() ? "mk/manual/" : "ok/manual/") + id;
}
QString CardAddition::content() const
{
    QStringList lines;
    for (const auto& text : steps)
        lines.append(steps.size() == 1 ? text : QString::number(lines.size() + 1) + ". " + text);
    return lines.join('\n');
}

namespace
{
// Stable file keys. The old control key must still resolve even though control
// is the fifth route entry. Never use a saved key as a printed operation number.
const QStringList routeAnchors{"mk", "mk/005", "mk/010", "mk/015", "mk/020", "mk/030"};

QString routeNumber(qsizetype position)
{
    return QString::number(5 * position).rightJustified(3, '0');
}

CardAddition decode(const QJsonObject& object)
{
    CardAddition item{object["id"].toString(), object["after"].toString(), object["setup"].toString(),
                      object["title"].toString(), object["workplace"].toString(), {}};
    for (const auto& step : object["steps"].toArray())
        item.steps.append(step.toString());
    return item;
}

bool validLine(const QString& text)
{
    return !text.trimmed().isEmpty() && std::none_of(text.cbegin(), text.cend(), [](QChar c)
    {
        return c.unicode() < 32 || c.unicode() == 0xfffe || c.unicode() == 0xffff;
    });
}
} // namespace

CardAdditions cardAdditions(const Parameters& p)
{
    CardAdditions result;
    for (const auto& value : p.json().value("cardAdditions").toArray())
        result.append(decode(value.toObject()));
    return result;
}

QJsonArray encodeCardAdditions(const CardAdditions& additions)
{
    QJsonArray rows;
    for (const auto& item : additions)
        rows.append(QJsonObject{{"id", item.id}, {"after", item.after}, {"setup", item.setup},
                                {"title", item.title}, {"workplace", item.workplace},
                                {"steps", QJsonArray::fromStringList(item.steps)}});
    return rows;
}

QString checkCardAdditions(const QJsonValue& value)
{
    if (value.isUndefined())
        return {};
    if (!value.isArray())
        return "Требуется список дополнительных операций и указаний.";
    static const QRegularExpression idPattern("^[a-zA-Z0-9_-]+$");
    QSet<QString> ids;
    for (const auto& v : value.toArray())
    {
        const auto object = v.toObject();
        const auto item = decode(object);
        if (object.size() != 6 || !object["setup"].isString() || !object["workplace"].isString() ||
            !idPattern.match(item.id).hasMatch() || ids.contains(item.id))
            return "Повреждена запись дополнительной операции или указания в карте.";
        ids.insert(item.id);
        if (!validLine(item.title) || (!item.workplace.isEmpty() && !validLine(item.workplace)))
            return "Проверьте название операции или указания и рабочее место.";
        if (item.steps.isEmpty() || !std::all_of(item.steps.cbegin(), item.steps.cend(), validLine))
            return "Введите содержание каждого перехода отдельной строкой.";
        if (item.route())
        {
            if (!routeAnchors.contains(item.after))
                return "Неизвестное место вставки в маршрутной карте.";
        }
        else if ((item.setup != "010" && item.setup != "020") || !item.workplace.isEmpty() ||
                 !item.after.startsWith("ok/") || item.after.startsWith("ok/manual/") || !validLine(item.after))
            return "Проверьте операцию и место вставки указания в операционной карте.";
    }
    return {};
}

QString operationNumber(const Parameters& p, const QString& base)
{
    if (base.isEmpty())
        return {};
    const auto anchor = "mk/" + base;
    int count = 0;
    for (const auto& value : p.json().value("cardAdditions").toArray())
    {
        const auto row = value.toObject();
        if (row["setup"].toString().isEmpty() && row["after"].toString() < anchor)
            ++count;
    }
    const auto position = routeAnchors.indexOf(anchor);
    return position < 0 ? QString{} : routeNumber(position + count);
}

void updateOperations(Project& project)
{
    const auto route = hasProfile(project.parameters) ? profileOperations(project) :
                       operations(project.parameters, project.calculations);
    const auto manual = cardAdditions(project.parameters);
    project.operations.clear();
    for (qsizetype i = 0; i <= route.size(); ++i)
    {
        const auto base = i ? route[i - 1].code : QString();
        if (i)
        {
            auto op = route[i - 1];
            op.baseCode = base;
            op.code = routeNumber(project.operations.size() + 1);
            project.operations.append(std::move(op));
        }
        const auto anchor = i ? "mk/" + base : QString("mk");
        for (const auto& item : manual)
            if (item.route() && item.after == anchor)
                project.operations.append({routeNumber(project.operations.size() + 1), item.title, "manual",
                                           item.content(), item.id, item.workplace});
    }
}
} // namespace pf
