#include "part_file.h"
#include "core/turning_profile.h"
#include "projects.h"
#include <QFile>
#include <QJsonDocument>
#include <QSaveFile>
#include <memory>
#include <miniz.h>
#include <stdexcept>

namespace pf
{
namespace
{
[[noreturn]] void fail(const QString& message)
{
    throw std::runtime_error(message.toStdString());
}
struct Reader
{
    mz_zip_archive zip{};
    ~Reader()
    {
        mz_zip_reader_end(&zip);
    }
};
struct Writer
{
    mz_zip_archive zip{};
    ~Writer()
    {
        mz_zip_writer_end(&zip);
    }
};
} // namespace
PartFile readPartFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        fail(file.errorString());
    constexpr auto limit = maximumStepBytes + 4 * 1024 * 1024;
    if (file.size() > limit)
        fail("Файл детали слишком велик.");
    const auto bytes = file.read(limit + 1);
    Reader reader;
    if (bytes.size() > limit || !mz_zip_reader_init_mem(&reader.zip, bytes.constData(), bytes.size(), 0))
        fail("Не удалось прочитать файл детали ParamForge.");
    const int count = int(mz_zip_reader_get_num_files(&reader.zip));
    if (count < 1 || count > 2)
        fail("Неверный состав файла детали.");
    QByteArray settings, step;
    for (int i = 0; i < count; ++i)
    {
        mz_zip_archive_file_stat stat{};
        if (!mz_zip_reader_file_stat(&reader.zip, i, &stat))
            fail("Повреждено оглавление файла детали.");
        const QByteArray name(stat.m_filename);
        const bool model = name == "source.step";
        auto& target = model ? step : settings;
        if ((!model && name != "part.json") || !target.isEmpty() || !stat.m_uncomp_size ||
            stat.m_uncomp_size > mz_uint64(model ? maximumStepBytes : 1000000))
            fail("Недопустимая запись в файле детали.");
        target.resize(qsizetype(stat.m_uncomp_size));
        if (!mz_zip_reader_extract_to_mem(&reader.zip, i, target.data(), target.size(), 0))
            fail("Повреждены настройки или исходная модель детали.");
    }
    return {decodeParameters(settings), step};
}
void writePartFile(const QString& path, const PartFile& part)
{
    const auto& p = part.parameters;
    const QJsonObject root =
        hasProfile(p) ? profileDocument(p)
                      : QJsonObject{{"schema", "kontur-project-v3"}, {"engineVersion", Version}, {"params", storedParameters(p)}};
    const auto document = QJsonDocument(root).toJson(QJsonDocument::Compact);
    if (document.size() > 1000000 || part.sourceStep.size() > maximumStepBytes)
        fail("Превышен допустимый размер файла детали.");
    Writer writer;
    if (!mz_zip_writer_init_heap(&writer.zip, 0, 0) ||
        !mz_zip_writer_add_mem(&writer.zip, "part.json", document.constData(), document.size(),
                               MZ_DEFAULT_LEVEL) ||
        (!part.sourceStep.isEmpty() && !mz_zip_writer_add_mem(&writer.zip, "source.step", part.sourceStep.constData(),
                                                              part.sourceStep.size(), MZ_DEFAULT_LEVEL)))
        fail("Не удалось собрать файл детали.");
    void* memory = nullptr;
    size_t size = 0;
    if (!mz_zip_writer_finalize_heap_archive(&writer.zip, &memory, &size))
        fail("Не удалось завершить файл детали.");
    const std::unique_ptr<void, decltype(&mz_free)> buffer(memory, &mz_free);
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly) ||
        file.write(static_cast<const char*>(memory), qint64(size)) != qint64(size) || !file.commit())
        fail(file.errorString());
}
} // namespace pf
