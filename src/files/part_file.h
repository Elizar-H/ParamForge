#pragma once
#include "core/model.h"

namespace pf
{
struct PartFile
{
    Parameters parameters;
    QByteArray sourceStep;
};
inline constexpr qsizetype maximumStepBytes = 128 * 1024 * 1024;
PartFile readPartFile(const QString& path);
void writePartFile(const QString& path, const PartFile& part);
} // namespace pf
