#include "analytic_step_copy_io.h"
#include "step_import.h"
#include <QDir>
#include <QFileInfo>
#include <QTemporaryFile>
#include <stdexcept>

namespace pf
{
void saveAnalyticStepCopy(const QString& newPath, const compute::MeridianProfile& profile, std::stop_token stop)
{
    if (stop.stop_requested())
        throw std::runtime_error("Сохранение копии STEP отменено.");
    const QFileInfo destination(newPath);
    const auto suffix = destination.suffix().toLower();
    if ((suffix != "step" && suffix != "stp") || !destination.dir().exists() ||
        destination.exists() || destination.isSymLink())
        throw std::runtime_error("Укажите новое имя копии .step или .stp. Существующие файлы не заменяются.");
    const auto step = buildAnalyticStepCopy(profile, stop);
    if (stop.stop_requested())
        throw std::runtime_error("Сохранение копии STEP отменено.");
    QTemporaryFile temporary(destination.dir().absoluteFilePath(QStringLiteral(".paramforge-step-XXXXXX")));
    if (!temporary.open() || temporary.write(step) != step.size() || !temporary.flush())
        throw std::runtime_error("Не удалось записать временную копию STEP.");
    temporary.close();
    if (temporary.error() != QFileDevice::NoError || stop.stop_requested() ||
        !temporary.rename(destination.absoluteFilePath()))
        throw std::runtime_error("Не удалось сохранить копию STEP без замены существующего файла.");
    temporary.setAutoRemove(false);
}
} // namespace pf
