#include "card_additions.h"
#include "compute/profile_planning.h"
#include "native_plan_adapter.h"
#include "profile_plan_adapter.h"
#include "turning_profile.h"

namespace pf
{
QVector<Plan> profilePlans(const Parameters& p, const Calculations& c)
{
    const auto setups = compute::planProfile(makeProfilePlanInput(p, c));
    QVector<Plan> plans;
    plans.reserve(static_cast<qsizetype>(setups.size()));
    for (const auto& setup : setups)
        plans.append(desktopPlan(setup));
    return plans;
}

QVector<Operation> profileOperations(const Project& project)
{
    const auto& p = project.parameters;
    const auto& c = project.calculations;
    const auto pr = profileOf(p);

    return {{"005", "Подготовка заготовки", "manual",
             (p.n("stockBore") > 0
                  ? QString("Полая заготовка Ø%1/Ø%2").arg(localized(p.n("stockDiameter")), localized(p.n("stockBore")))
                  : QString("Круглый пруток Ø%1").arg(localized(p.n("stockDiameter")))) +
                 " × " + localized(c.rawStockLength) + " мм. Вылет " + localized(c.stockOverhang) + " мм."},
            {"010", "Токарная, первая сторона", "nc",
             "Закрепить заготовку. G54 Z0 — " + pr.datumCaption(false) + ". Исходный торец Z+" +
                 localized(p.n("frontFacingAllowance")) + " мм. Обработать поверхности по УП " + operationNumber(p, "010") + "."},
            {"015", "Отрезка и ручная переустановка", "manual",
             "Отрезать за пределами детали от Z" + localized(c.partingFrontZ) + " до Z" + localized(c.partingBackZ) +
                 " мм, оставить " + localized(p.n("trimAllowance")) +
                 " мм на задний торец. Перевернуть, закрепить в мягких кулачках на поясе Ø" +
                 localized(c.softJawPocketDiameter) + ", " + localized(c.secondClampStart) + "…" +
                 localized(c.secondClampEnd) + " мм от первого торца."},
            {"020", "Токарная, вторая сторона", "nc",
             "G54 Z0 — " + pr.datumCaption(true) + ". Подрезать до общей длины " + localized(c.targetLength) +
                 " мм и выполнить переходы " + operationNumber(p, "020") + "."},
            {"030", "Контроль размеров", "manual",
             "Проверить наружные ступени, длину и размеры отверстия при его наличии по операционной карте."}};
}
} // namespace pf
