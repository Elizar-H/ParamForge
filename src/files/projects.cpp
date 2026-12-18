#include "projects.h"
#include "core/engine.h"
#include "core/card_additions.h"
#include "core/operations.h"
#include "core/tolerances.h"
#include "core/turning_profile.h"
#include "core/verifier.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QTemporaryDir>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>
#include <vector>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace pf
{
namespace
{
[[noreturn]] void fail(const QString& message)
{
    throw std::runtime_error(message.toUtf8().constData());
}
void checkKeys(const QJsonObject& object, const QSet<QString>& allowed)
{
    for (auto i = object.begin(); i != object.end(); ++i)
        if (!allowed.contains(i.key()))
            fail("Неизвестное поле: " + i.key());
}
void checkTextEntries(const QJsonObject& params, const QString& key)
{
    const auto value = params.value(key);
    if (value.isUndefined())
        return;
    if (!value.isObject())
        fail("Требуется словарь текстовых значений: " + key);
    const auto entries = value.toObject();
    for (auto it = entries.begin(); it != entries.end(); ++it)
        if (!it.value().isString())
            fail("Требуется текст строки: " + key + "/" + it.key());
}
QStringList profileFields()
{
    QStringList keys{"partName",      "material",   "controller",      "simulationBlank",   "autoStock",
                     "stockDiameter", "stockBore",  "autoBlankLength", "autoBlankOverhang", "blankLength",
                     "blankOverhang", "gripLength", "chuckClearance",  "cutoffWidth",       "frontFacingAllowance",
                     "trimAllowance", "clearanceX", "clearanceZ",      "finishAllowance",   "rpmMax"};
    for (const auto& item : schema()["cardFields"].toArray())
        keys.append(item.toObject()["key"].toString());
    keys.append("autoStockDiameter");
    keys.append("autoStockBore");
    keys.append("cardOverrides");
    keys.append("cardAdditions");
    keys.append("surfaceNames");
    keys.removeDuplicates();
    return keys;
}
void writeDocument(const QJsonObject& root, const QString& path)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly))
        fail(file.errorString());
    const auto bytes = QJsonDocument(root).toJson(QJsonDocument::Indented);
    if (file.write(bytes) != bytes.size() || !file.commit())
        fail(file.errorString());
}
QByteArray readParameterFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        fail(file.errorString());
    if (file.size() > 1000000)
        fail("Файл параметров превышает 1 МБ.");
    const auto bytes = file.read(1000001);
    if (bytes.size() > 1000000)
        fail("Файл параметров превышает 1 МБ.");
    return bytes;
}
} // namespace
Parameters importParameters(const QString& path)
{
    return decodeParameters(readParameterFile(path));
}
Parameters decodeParameters(const QByteArray& bytes)
{
    try
    {
        std::vector<std::set<std::string>> keys;
        const nlohmann::json::parser_callback_t callback =
            [&](int depth, nlohmann::json::parse_event_t event, nlohmann::json& value)
        {
            if (depth > 32)
                throw std::runtime_error("Слишком большая вложенность JSON.");
            if (event == nlohmann::json::parse_event_t::object_start)
                keys.emplace_back();
            if (event == nlohmann::json::parse_event_t::key && !keys.back().insert(value.get<std::string>()).second)
                throw std::runtime_error("Повторяющееся поле JSON.");
            if (event == nlohmann::json::parse_event_t::object_end)
                keys.pop_back();
            return true;
        };
        const auto validated = nlohmann::json::parse(bytes.begin(), bytes.end(), callback);
        if (!validated.is_object())
            fail("Файл должен содержать объект параметров.");
    }
    catch (const std::exception& e)
    {
        fail("Некорректный JSON UTF-8: " + QString::fromUtf8(e.what()));
    }
    auto root = QJsonDocument::fromJson(bytes).object();
    if (root.contains("profile") || root.value("schema").toString().startsWith("paramforge-turning"))
    {
        checkKeys(root, {"schema", "engineVersion", "params", "profile"});
        const bool rounded = root["schema"] == "paramforge-turning-v2";
        const bool blind = root["schema"] == "paramforge-turning-v4";
        const bool profiledBore = root["schema"] == "paramforge-turning-v3";
        if ((!blind && !profiledBore && !rounded && root["schema"] != "paramforge-turning-v1") || !root["profile"].isObject() || !root["params"].isObject())
            fail("Неизвестная версия или повреждённый файл проекта профиля.");
        const auto values = root["params"].toObject();
        checkTextEntries(values, "cardOverrides");
        if (const auto error = checkCardAdditions(values.value("cardAdditions")); !error.isEmpty())
            fail(error);
        checkTextEntries(values, "surfaceNames");
        const auto keys = profileFields();
        checkKeys(values, QSet<QString>(keys.begin(), keys.end()));
        const Parameters defaults;
        for (auto it = values.begin(); it != values.end(); ++it)
            if (it->type() != ((it.key() == "autoStockDiameter" || it.key() == "autoStockBore")
                                   ? QJsonValue::Bool : defaults.json()[it.key()].type()))
                fail("Неверный тип параметра: " + it.key());
        Parameters p(values);
        // Projects written before this option existed always included WORKPIECE.
        if (!values.contains("simulationBlank"))
            p.set("simulationBlank", true);
        auto pr = TurningProfile::fromJson(root["profile"].toObject());
        if (blind != pr.blind.has_value())
            fail("Версия файла и данные дна отверстия не согласованы.");
        if (!blind && profiledBore != pr.hasBoreArc())
            fail("Версия файла и данные внутренней дуги не согласованы.");
        if (!blind && !profiledBore && rounded != pr.hasShoulderFillet())
            fail("Версия файла и данные о скруглении уступа не согласованы.");
        if (pr.outer.isEmpty())
            fail("В проекте нет наружных поверхностей.");
        p.set("turning", pr.json());
        return resolveProfile(p);
    }
    if (root.contains("project"))
    {
        checkKeys(root, {"project", "ok", "errors", "warnings"});
        if (!root["project"].isObject() || !root["project"].toObject()["params"].isObject())
            fail("В project требуется объект params.");
        root = root["project"].toObject();
    }
    if (root.contains("params"))
    {
        checkKeys(root, {"schema", "engineVersion", "id", "version", "ncFileName", "programName", "params", "geometry",
                         "calculations", "operations", "transitions", "moves", "nc", "routeHtml", "technologyHtml",
                         "warnings", "verification", "programs"});
        if (!root["params"].isObject())
            fail("Параметры должны быть объектом JSON.");
        root = root["params"].toObject();
    }
    checkTextEntries(root, "cardOverrides");
    if (const auto error = checkCardAdditions(root.value("cardAdditions")); !error.isEmpty())
        fail(error);
    checkTextEntries(root, "surfaceNames");
    const auto defaults = schema()["defaults"].toObject();
    for (auto i = root.begin(); i != root.end(); ++i)
    {
        if (i.key() == "autoStockDiameter" || i.key() == "autoStockBore")
        {
            if (!i->isBool())
                fail("Неверный тип параметра: " + i.key());
            continue;
        }
        if (!defaults.contains(i.key()))
            fail("Неизвестный параметр: " + i.key());
        const auto expected = defaults[i.key()];
        if (i->type() != expected.type())
            fail("Неверный тип параметра: " + i.key());
    }
    Parameters p(root);
    if (!root.contains("simulationBlank"))
        p.set("simulationBlank", true);
    const auto errors = validate(p);
    if (!errors.isEmpty())
        fail(errors.first().message);
    return resolveStock(p);
}
QJsonObject storedParameters(const Parameters& p)
{
    auto values = p.json();
    // Older readers reject unknown keys. A project with no additional rows
    // should remain readable even after inserting and removing a note.
    if (values.value("cardAdditions") == QJsonValue(QJsonArray{}))
        values.remove("cardAdditions");
    return values;
}
void saveParameters(const Project& project, const QString& path)
{
    if (hasProfile(project.parameters))
    {
        saveProfileParameters(project.parameters, path);
        return;
    }
    const auto errors = validate(project.parameters);
    if (!errors.isEmpty())
        fail(errors.first().message);
    writeDocument(QJsonObject{{"schema", "kontur-project-v3"},
                              {"engineVersion", Version},
                              {"id", project.id},
                              {"params", storedParameters(project.parameters)}},
                  path);
}
QJsonObject profileDocument(const Parameters& parameters)
{
    const auto values = storedParameters(resolveProfile(parameters));
    QJsonObject common;
    for (const auto& key : profileFields())
        if (values.contains(key))
            common.insert(key, values[key]);
    // An older reader must refuse a rounded part instead of cutting a sharp corner.
    const auto profile = profileOf(parameters);
    return {{"schema", profile.blind ? "paramforge-turning-v4" :
                       profile.hasBoreArc() ? "paramforge-turning-v3" :
                       profile.hasShoulderFillet() ? "paramforge-turning-v2" : "paramforge-turning-v1"},
            {"engineVersion", Version},
            {"params", common},
            {"profile", values["turning"]}};
}
void saveProfileParameters(const Parameters& parameters, const QString& path)
{
    writeDocument(profileDocument(parameters), path);
}
QStringList exportProject(const Project& project, const QString& folder)
{
    if (project.analyticMachining)
        fail("Для УП со скруглением нужны исходный STEP и параметры обоих установов.");
    const auto canonical = generate(project.parameters);
    // Compatibility JSON intentionally omits working data used by the cards,
    // such as transition allowances and individual strokes.
    if (!canonical.ok() || *canonical.project != project)
        fail("Результаты устарели: выполните расчёт перед выпуском.");
    QVector<std::pair<QString, QByteArray>> outputs = {{"Маршрутная карта.docx", routeCard(project)},
                                                       {"Операционная карта.docx", technologyCard(project)}};
    for (const auto& p : project.programs)
    {
        if (!p.verification.ok || !verify(p.text, project.parameters, p.setup).ok)
            fail("УП не прошла статическую проверку.");
        outputs.append({p.fileName, p.text.toUtf8()});
    }
    return detail::writeVerifiedKit(folder, outputs);
}

QStringList detail::writeVerifiedKit(const QString& folder, const QVector<QPair<QString, QByteArray>>& artifacts,
                                     std::stop_token stop)
{
    const auto requireActive = [&] {
        if (stop.stop_requested())
            fail("Выпуск комплекта отменён.");
    };
    requireActive();
    if (folder.trimmed().isEmpty() || artifacts.isEmpty())
        fail("Не выбрана папка или комплект пуст.");
    QSet<QString> names;
    for (const auto& [name, bytes] : artifacts)
    {
        const auto key = name.toCaseFolded();
        if (name.isEmpty() || name == "." || name == ".." || name.contains('/') || name.contains('\\') ||
            name.contains(':') || bytes.isEmpty() || names.contains(key))
            fail("Недопустимое имя или содержимое файла комплекта.");
        names.insert(key);
    }
    QDir destination(QFileInfo(folder).absoluteFilePath());
    if (!destination.exists() && !QDir().mkpath(destination.path()))
        fail("Не удалось создать папку комплекта.");
    QLockFile lock(destination.filePath(".paramforge-export.lock"));
    if (!lock.tryLock(0))
        fail("В эту папку уже выполняется выпуск.");
    int index = 1;
    QString name;
    do
    {
        name = "Комплект " + QString::number(index++);
    } while (destination.exists(name) || QFileInfo(destination.filePath(name)).isSymLink());
    QTemporaryDir staging(destination.filePath(".paramforge-kit-XXXXXX"));
    if (!staging.isValid())
        fail("Не удалось создать папку комплекта.");

    const auto finalPath = destination.filePath(name);
    QStringList created;
    for (const auto& [fileName, bytes] : artifacts)
    {
        requireActive();
        QFile file(QDir(staging.path()).filePath(fileName));
        if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly) || file.write(bytes) != bytes.size() || !file.flush())
            fail(file.errorString());
        file.close();
        if (file.error() != QFileDevice::NoError || !file.open(QIODevice::ReadOnly) || file.readAll() != bytes ||
            file.error() != QFileDevice::NoError)
            fail("Файл комплекта изменился при записи: " + fileName);
        created.append(QDir(finalPath).filePath(fileName));
    }
    requireActive();
#ifdef Q_OS_WIN
    // Both paths are siblings. No replacement and no copy across volumes.
    const auto from = QDir::toNativeSeparators(staging.path()).toStdWString();
    const auto to = QDir::toNativeSeparators(finalPath).toStdWString();
    const bool renamed = ::MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH) != 0;
#else
    const bool renamed = destination.rename(QFileInfo(staging.path()).fileName(), name);
#endif
    if (!renamed)
        fail("Не удалось сохранить комплект без замены существующей папки.");
    staging.setAutoRemove(false);
    return created;
}
} // namespace pf
