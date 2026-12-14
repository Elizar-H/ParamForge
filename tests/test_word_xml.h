#pragma once
#include <QByteArray>
#include <miniz.h>

inline QByteArray wordXml(const QByteArray& bytes)
{
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_mem(&zip, bytes.constData(), size_t(bytes.size()), 0))
        return {};
    size_t length = 0;
    auto data = mz_zip_reader_extract_file_to_heap(&zip, "word/document.xml", &length, 0);
    const QByteArray xml(static_cast<const char*>(data), qsizetype(length));
    mz_free(data);
    mz_zip_reader_end(&zip);
    return xml;
}
