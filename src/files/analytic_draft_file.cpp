#include "analytic_draft_file.h"
#include <QByteArrayView>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryFile>
#include <QtEndian>
#include <miniz.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace pf
{
namespace
{
using Json = nlohmann::json;
constexpr auto schema = "paramforge-turning-analytic-draft-v1";
constexpr qsizetype sourceLimit = 128 * 1024 * 1024, settingsLimit = 4096;
constexpr qsizetype archiveLimit = sourceLimit + 4 * 1024 * 1024;
constexpr std::string_view settingsName = "part.json", sourceName = "source.step";
constexpr qsizetype localHeader = 30, centralHeader = 46, trailerSize = 22, descriptorSize = 16;
constexpr qsizetype centralSize = 2 * centralHeader + qsizetype(settingsName.size() + sourceName.size());
constexpr auto badZip = "Повреждён или не поддерживается архив аналитического черновика.";
constexpr auto badSettings = "Неверные данные аналитического черновика.";

void require(bool condition, const char* reason)
{
    if (!condition)
        throw std::runtime_error(reason);
}

bool validId(std::string_view id)
{
    return !id.empty() && id.size() <= 64 && std::ranges::all_of(id, [](unsigned char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_' || c == '.' || c == ':' || c == '/';
    });
}

bool validHash(std::string_view hash)
{
    return hash.size() == 64 && std::ranges::all_of(hash, [](unsigned char c) {
        return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
    });
}

QByteArray sourceHash(QByteArrayView source)
{
    return QCryptographicHash::hash(source, QCryptographicHash::Sha256).toHex();
}

struct Settings
{
    std::string hash, id;
    double radius;
};

Settings decodeSettings(const QByteArray& bytes)
{
    require(!bytes.isEmpty() && !bytes.contains('\0'), badSettings);
    try
    {
        std::set<std::string> keys;
        const auto root = Json::parse(bytes.cbegin(), bytes.cend(), [&](int depth, Json::parse_event_t event, Json& node) {
            require(depth <= 2, badSettings);
            if (event == Json::parse_event_t::key)
                require(keys.insert(node.get_ref<const std::string&>()).second,
                        "Повторяющиеся поля аналитического черновика не допускаются.");
            return true;
        });
        require(root.is_object() && root.size() == 4 && root.contains("schema") && root.contains("sourceSha256") &&
                root.contains("filletId") && root.contains("radiusMm") && root["schema"] == schema &&
                root["sourceSha256"].is_string() && root["filletId"].is_string() && root["radiusMm"].is_number(), badSettings);
        Settings result{root["sourceSha256"].get<std::string>(), root["filletId"].get<std::string>(), root["radiusMm"].get<double>()};
        require(validHash(result.hash) && validId(result.id) && std::isfinite(result.radius) && result.radius > 0., badSettings);
        return result;
    }
    catch (const Json::exception&)
    {
        throw std::runtime_error(badSettings);
    }
}

struct Reader
{
    mz_zip_archive zip{};
    ~Reader() { mz_zip_reader_end(&zip); }
};
struct Writer
{
    mz_zip_archive zip{};
    ~Writer() { mz_zip_writer_end(&zip); }
};
struct Entry
{
    qsizetype begin, end, uncompressed;
    mz_uint index;
    bool source;
};

template<class UInt> UInt little(QByteArrayView b, qsizetype i)
{
    require(i >= 0 && i <= b.size() - qsizetype(sizeof(UInt)), badZip);
    return qFromLittleEndian<UInt>(b.data() + i);
}
quint16 u16(QByteArrayView b, qsizetype i) { return little<quint16>(b, i); }
quint32 u32(QByteArrayView b, qsizetype i) { return little<quint32>(b, i); }

std::array<Entry, 2> openArchive(Reader& archive, QByteArrayView bytes)
{
    const auto end = bytes.size() - trailerSize;
    require(bytes.size() <= archiveLimit && end > centralSize && u32(bytes, 0) == 0x04034b50 &&
            u32(bytes, end) == 0x06054b50 && u16(bytes, end + 4) == 0 && u16(bytes, end + 6) == 0 &&
            u16(bytes, end + 8) == 2 && u16(bytes, end + 10) == 2 && u32(bytes, end + 12) == centralSize &&
            u16(bytes, end + 20) == 0, badZip);
    const auto cd = qsizetype(u32(bytes, end + 16));
    require(cd > 0 && cd == end - centralSize, badZip);
    require(mz_zip_reader_init_mem(&archive.zip, bytes.data(), size_t(bytes.size()), 0) &&
            !mz_zip_is_zip64(&archive.zip) && mz_zip_reader_get_num_files(&archive.zip) == 2 &&
            mz_zip_get_central_dir_size(&archive.zip) == size_t(centralSize), badZip);
    std::array<Entry, 2> entries{};
    bool foundMeta = false, foundSource = false;
    auto i = cd;
    for (mz_uint member = 0; member != entries.size(); ++member)
    {
        require(i + centralHeader <= end && u32(bytes, i) == 0x02014b50 &&
                u16(bytes, i + 30) == 0 && u16(bytes, i + 32) == 0 && u16(bytes, i + 34) == 0, badZip);
        const auto nameLength = qsizetype(u16(bytes, i + 28));
        require(i + centralHeader + nameLength <= end, badZip);
        const std::string_view name(bytes.data() + i + centralHeader, size_t(nameLength));
        const bool model = name == sourceName;
        require((model && !foundSource) || (name == settingsName && !foundMeta), badZip);
        (model ? foundSource : foundMeta) = true;
        mz_zip_archive_file_stat stat{};
        require(mz_zip_reader_file_stat(&archive.zip, member, &stat) && stat.m_is_supported &&
                !stat.m_is_directory && !stat.m_is_encrypted && (stat.m_method == 0 || stat.m_method == 8) &&
                (stat.m_bit_flag & ~0x080eu) == 0 && stat.m_uncomp_size > 0 &&
                stat.m_uncomp_size <= mz_uint64(model ? sourceLimit : settingsLimit) && stat.m_comp_size > 0 &&
                stat.m_comp_size <= mz_uint64(cd) && (stat.m_method != 0 || stat.m_comp_size == stat.m_uncomp_size), badZip);
        const auto osMode = (stat.m_external_attr >> 16) & 0170000u;
        require((osMode == 0 || osMode == 0100000u) && stat.m_local_header_ofs == u32(bytes, i + 42), badZip);
        const auto off = qsizetype(stat.m_local_header_ofs);
        require(off <= cd - localHeader - nameLength && u32(bytes, off) == 0x04034b50 &&
                u16(bytes, off + 6) == stat.m_bit_flag && u16(bytes, off + 8) == stat.m_method &&
                u16(bytes, off + 26) == nameLength && u16(bytes, off + 28) == 0 &&
                std::string_view(bytes.data() + off + localHeader, size_t(nameLength)) == name, badZip);
        const auto payloadEnd = off + localHeader + nameLength + qsizetype(stat.m_comp_size);
        const bool descriptor = (stat.m_bit_flag & 8u) != 0;
        const auto entryEnd = payloadEnd + (descriptor ? descriptorSize : 0);
        require(entryEnd <= cd, badZip);
        const auto localNumber = [&](qsizetype pos, mz_uint64 expected) {
            const auto value = u32(bytes, off + pos);
            return value == expected || (descriptor && value == 0);
        };
        require(localNumber(14, stat.m_crc32) && localNumber(18, stat.m_comp_size) && localNumber(22, stat.m_uncomp_size), badZip);
        if (descriptor)
            require(u32(bytes, payloadEnd) == 0x08074b50 && u32(bytes, payloadEnd + 4) == stat.m_crc32 &&
                    u32(bytes, payloadEnd + 8) == stat.m_comp_size && u32(bytes, payloadEnd + 12) == stat.m_uncomp_size, badZip);
        entries[member] = {off, entryEnd, qsizetype(stat.m_uncomp_size), member, model};
        i += centralHeader + nameLength;
    }
    require(foundMeta && foundSource && i == end, badZip);
    std::ranges::sort(entries, {}, &Entry::begin);
    require(entries[0].begin == 0 && entries[0].end == entries[1].begin && entries[1].end == cd &&
            mz_zip_validate_archive(&archive.zip, MZ_ZIP_FLAG_VALIDATE_HEADERS_ONLY), badZip);
    return entries;
}

QByteArray extract(Reader& archive, const Entry& entry)
{
    QByteArray content(entry.uncompressed, Qt::Uninitialized);
    require(mz_zip_reader_extract_to_mem(&archive.zip, entry.index, content.data(), size_t(content.size()), 0), badZip);
    return content;
}
} // namespace

AnalyticDraftFile readAnalyticDraftFile(const QString& path, std::stop_token stop)
{
    require(!stop.stop_requested(), "Чтение аналитического черновика отменено.");
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Не удалось открыть файл аналитического черновика.");
    require(file.size() <= archiveLimit, badZip);
    const auto bytes = file.read(archiveLimit + 1);
    require(file.error() == QFileDevice::NoError && bytes.size() <= archiveLimit, badZip);
    Reader archive;
    const auto entries = openArchive(archive, bytes);
    require(!stop.stop_requested(), "Чтение аналитического черновика отменено.");
    const auto sourceIndex = entries[0].source ? 0u : 1u;
    auto settings = decodeSettings(extract(archive, entries[1u - sourceIndex]));
    auto model = extract(archive, entries[sourceIndex]);
    require(!stop.stop_requested(), "Чтение аналитического черновика отменено.");
    require(sourceHash(model).toStdString() == settings.hash, "Контрольная сумма вложенной исходной модели STEP не совпадает.");
    return {std::move(model), std::move(settings.id), settings.radius};
}

void writeAnalyticDraftCopy(const QString& path, const AnalyticDraftFile& draft, std::stop_token stop)
{
    require(!stop.stop_requested(), "Сохранение аналитического черновика отменено.");
    const QFileInfo destination(path);
    require(destination.suffix().compare(QStringLiteral("pfarc"), Qt::CaseInsensitive) == 0 && destination.dir().exists(),
            "Выберите существующую папку и новое имя аналитического черновика с расширением .pfarc.");
    require(!destination.exists() && !destination.isSymLink(), "Файл аналитического черновика уже существует.");
    require(!draft.sourceStep.isEmpty() && draft.sourceStep.size() <= sourceLimit && validId(draft.filletId) &&
            std::isfinite(draft.radiusMm) && draft.radiusMm > 0., badSettings);
    const auto settings = Json{{"schema", schema}, {"sourceSha256", sourceHash(draft.sourceStep).toStdString()},
                               {"filletId", draft.filletId}, {"radiusMm", draft.radiusMm}}.dump();
    Writer writer;
    constexpr auto flags = mz_uint(MZ_DEFAULT_LEVEL) | mz_uint(MZ_ZIP_FLAG_ASCII_FILENAME);
    require(mz_zip_writer_init_heap(&writer.zip, 0, 0) &&
            mz_zip_writer_add_mem(&writer.zip, settingsName.data(), settings.data(), settings.size(), flags) &&
            mz_zip_writer_add_mem(&writer.zip, sourceName.data(), draft.sourceStep.constData(), size_t(draft.sourceStep.size()), flags),
            "Не удалось собрать архив аналитического черновика.");
    void* heap = nullptr;
    size_t size = 0;
    require(mz_zip_writer_finalize_heap_archive(&writer.zip, &heap, &size), "Не удалось завершить архив аналитического черновика.");
    const std::unique_ptr<void, decltype(&mz_free)> storage(heap, &mz_free);
    require(size <= size_t(archiveLimit), badZip);
    require(!stop.stop_requested(), "Сохранение аналитического черновика отменено.");
    {
        Reader check;
        openArchive(check, QByteArrayView(static_cast<const char*>(heap), qsizetype(size)));
    }
    QTemporaryFile temporary(destination.dir().absoluteFilePath(QStringLiteral(".paramforge-arc-XXXXXX")));
    require(temporary.open() && temporary.write(static_cast<const char*>(heap), qint64(size)) == qint64(size) &&
            temporary.flush(), "Не удалось записать временный аналитический черновик.");
    temporary.close();
    // Unlike QFile::rename, QTemporaryFile only attempts an atomic rename and
    // refuses an existing destination; no copy fallback or replace is permitted.
    require(!stop.stop_requested(), "Сохранение аналитического черновика отменено.");
    require(temporary.error() == QFileDevice::NoError && temporary.rename(destination.absoluteFilePath()),
            "Не удалось сохранить копию аналитического черновика без замены существующего файла.");
    temporary.setAutoRemove(false);
}
} // namespace pf
