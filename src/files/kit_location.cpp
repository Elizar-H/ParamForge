#include "kit_location.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QTemporaryDir>
#include <stdexcept>

namespace pf
{
namespace
{
[[noreturn]] void moveError(const QString& message)
{
    throw std::runtime_error(message.toStdString());
}

QByteArray digest(const QString& path)
{
    QFile file(path);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!file.open(QIODevice::ReadOnly) || !hash.addData(&file))
        moveError("Не удалось прочитать файл: " + path);
    return hash.result();
}
}

QStringList moveExportedKit(const QStringList& files, const QString& destinationRoot)
{
    if (files.isEmpty() || destinationRoot.isEmpty() || !QFileInfo(destinationRoot).isDir())
        moveError("Выберите существующую папку для комплекта.");
    const QDir original(QFileInfo(files.first()).absolutePath());
    QDir destination(QFileInfo(destinationRoot).canonicalFilePath());
    QStringList names;
    for (const QString& path : files)
    {
        const QFileInfo file(path);
        if (!file.isFile() || file.isSymLink() || file.absoluteDir() != original || names.contains(file.fileName()))
            moveError("Исходный файл комплекта недоступен: " + path);
        names.append(file.fileName());
    }
    QDir parent = original;
    parent.cdUp();
    if (parent == destination)
        return files;
    for (QDir ancestor = destination;;)
    {
        if (ancestor == original)
            moveError("Выберите папку за пределами исходного комплекта.");
        if (!ancestor.cdUp())
            break;
    }
    QLockFile lock(destination.filePath(".paramforge-export.lock"));
    if (!lock.tryLock(0))
        moveError("В выбранной папке уже выполняется выпуск или перенос комплекта.");
    QString name = original.dirName();
    for (int n = 1; destination.exists(name); ++n)
        name = "Комплект " + QString::number(n);
    const QDir target(destination.filePath(name));
    QStringList result;
    for (const auto& file : names)
        result.append(target.filePath(file));

    QTemporaryDir copies(destination.filePath(".paramforge-copy-XXXXXX"));
    if (!copies.isValid())
        moveError("Не удалось создать временную папку в " + destination.path());
    for (const auto& file : names)
    {
        if (!QFile::copy(original.filePath(file), copies.filePath(file)))
            moveError("Не удалось скопировать " + file);
    }

    // Keep originals on their own volume until every file is verified and the new kit is visible.
    QTemporaryDir originals(original.filePath(".paramforge-move-XXXXXX"));
    if (!originals.isValid())
        moveError("Нет доступа к исходной папке комплекта.");
    QStringList staged;
    try
    {
        for (const auto& file : names)
        {
            if (!QFile::rename(original.filePath(file), originals.filePath(file)))
                moveError("Не удалось переместить " + file + ". Возможно, файл открыт в другой программе.");
            staged.append(file);
            if (digest(originals.filePath(file)) != digest(copies.filePath(file)))
                moveError("Содержимое файла изменилось во время переноса: " + file);
        }
        if (!destination.rename(QFileInfo(copies.path()).fileName(), name))
            moveError("Не удалось сохранить комплект в выбранной папке.");
        copies.setAutoRemove(false);
    }
    catch (...)
    {
        bool restored = true;
        for (const auto& file : staged)
            if (!QFile::rename(originals.filePath(file), original.filePath(file)))
                restored = false;
        if (!restored)
        {
            originals.setAutoRemove(false);
            moveError("Перенос прерван. Исходные файлы сохранены в " + originals.path() + " и " + original.path());
        }
        throw;
    }
    originals.remove();
    parent.rmdir(original.dirName()); // A user-added file keeps the original directory alive.
    return result;
}
}
