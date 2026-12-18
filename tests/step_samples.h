#pragma once

#include <QDir>
#include <QDirListing>
#include <QMap>

// Geometry and display regressions still cover the full set, including
// the grip and tool failures used only by tests.
inline QMap<QString, QString> turningSamples(const QDir& root)
{
    using Flag = QDirListing::IteratorFlag;
    QMap<QString, QString> result;
    for (const auto* folder : {"Модели", "tests/fixtures/turning"})
        for (const auto& entry : QDirListing(root.filePath(folder), {"*.step"}, Flag::FilesOnly | Flag::Recursive))
            result.insert(entry.fileName(), entry.filePath());
    return result;
}
