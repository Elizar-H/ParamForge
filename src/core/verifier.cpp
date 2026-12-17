#include "verifier.h"
#include "card_additions.h"
#include "compute/nc_verify.h"
#include "engine.h"
#include "planning.h"
#include "tooling.h"
#include "turning_profile.h"
#include <cmath>
#include <exception>
#include <utility>

namespace pf
{
static bool sameSetup(const Setup& a, const Setup& b)
{
    const auto near = [](double x, double y) { return std::abs(x - y) <= 1.e-8; };
    return a.id == b.id && a.flipped == b.flipped && near(a.stockFrontZ, b.stockFrontZ)
           && near(a.jawsFrontZ, b.jawsFrontZ) && near(a.gripLength, b.gripLength)
           && near(a.gripDiameter, b.gripDiameter) && near(a.rearZ, b.rearZ);
}

static bool finiteSetup(const Setup& setup)
{
    return std::isfinite(setup.stockFrontZ) && std::isfinite(setup.jawsFrontZ) &&
           std::isfinite(setup.gripLength) && std::isfinite(setup.gripDiameter) && std::isfinite(setup.rearZ);
}

static Verification verifyProgramImpl(const QString& text, const Parameters& p, const Setup& setup,
                                      const Plan* validatedPlan)
{
    Verification result;
    auto fail = [&](const QString& message)
    {
        if (result.errors.size() < 100)
            result.errors.append(message);
    };
    const auto finish = [&]
    {
        result.ok = result.errors.isEmpty();
        return result;
    };
    if (text.size() > 1000000 || text.trimmed().isEmpty())
    {
        fail("Пустая или слишком большая УП.");
        return finish();
    }
    for (const auto& f : fields())
        if (!std::isfinite(p.n(f.key)) || std::abs(p.n(f.key)) > 10000)
        {
            fail("Для проверки нужны конечные параметры в рабочем диапазоне.");
            return finish();
        }
    const auto controller = p.s("controller");
    const bool siemens = controller == "sinumerik840dsl";
    if (!siemens && controller != "axioma")
    {
        fail("Неизвестный профиль ЧПУ.");
        return finish();
    }
    if (!finiteSetup(setup) || setup.id != operationNumber(p, setup.flipped ? "020" : "010"))
    {
        fail("Некорректный установ УП.");
        return finish();
    }
    const auto profile = hasProfile(p) ? std::optional<TurningProfile>(profileOf(p)) : std::nullopt;
    QVector<Plan> profilePlans;
    if (!validatedPlan)
    {
        const auto toolErrors = profile ? validateProfile(p, &profilePlans) : validateToolSetup(p);
        if (!toolErrors.isEmpty())
        {
            fail(toolErrors.first().message);
            return finish();
        }
        if (profile)
        {
            for (const auto& plan : std::as_const(profilePlans))
                if (plan.setup.id == setup.id)
                    validatedPlan = &plan;
            if (!validatedPlan)
            {
                fail("В расчётном маршруте нет заданного установа УП.");
                return finish();
            }
        }
    }
    const auto c = calculate(p);
    if (!profile && !setup.flipped && c.cutLength > p.n("boringOverhang") - 5 + 1e-8)
    {
        fail("Глубина обработки превышает доступный вылет расточной оправки.");
        return finish();
    }
    if (!profile && !setup.flipped && (p.n("stockBore") < boringTool(p).minBore || c.clearIn < boringTool(p).minBore))
    {
        fail("Отверстие с учётом отвода меньше допустимого для выбранной оправки.");
        return finish();
    }
    std::optional<Plan> sleevePlan;
    if (!validatedPlan)
    {
        // Verify the exact planned motion independently of the block numbers and
        // comments. Do not call generate(): it invokes this verifier itself.
        sleevePlan = setup.flipped ? secondSetup(p, c) : firstSetup(p, c);
        validatedPlan = &*sleevePlan;
    }
    if (!sameSetup(setup, validatedPlan->setup))
    {
        fail("Параметры установа УП отличаются от расчётного плана.");
        return finish();
    }
    std::vector<compute::NcToolSetting> configuredTools;
    std::vector<int> expectedCuttingTools;
    if (profile)
    {
        configuredTools.reserve(static_cast<std::size_t>(profile->tools.size()));
        for (const auto& item : profile->tools)
            configuredTools.push_back({static_cast<double>(item.number), static_cast<double>(item.corrector)});
        for (const auto& transition : validatedPlan->transitions)
        {
            const int number = transition.tool.mid(1).toInt();
            if (expectedCuttingTools.empty() || expectedCuttingTools.back() != number)
                expectedCuttingTools.push_back(number);
        }
    }
    else
    {
        configuredTools.push_back({p.n("outerToolNumber"), p.n("outerCorrector")});
        expectedCuttingTools.push_back(static_cast<int>(p.n("outerToolNumber")));
        if (!setup.flipped)
        {
            configuredTools.push_back({p.n("bodyToolNumber"), p.n("bodyCorrector")});
            configuredTools.push_back({p.n("boringToolNumber"), p.n("boringCorrector")});
            expectedCuttingTools.insert(expectedCuttingTools.end(), {
                static_cast<int>(p.n("bodyToolNumber")), static_cast<int>(p.n("outerToolNumber")),
                static_cast<int>(p.n("boringToolNumber"))});
        }
    }

    // Independently project only the approved expectations consumed by the verifier.
    // Do not use the postprocessor's translator, line numbering, or formatting.
    std::vector<compute::NcInstruction> expected;
    expected.reserve(static_cast<std::size_t>(validatedPlan->instructions.size()));
    for (const auto& instruction : validatedPlan->instructions)
    {
        if (instruction.kind == InstructionKind::Tool)
            expected.push_back({compute::NcInstructionKind::Tool, {}, instruction.tool});
        else if (instruction.kind == InstructionKind::Motion)
        {
            const auto& move = instruction.motion;
            const auto mode = move.mode == "G0" ? compute::MotionMode::Rapid :
                              move.mode == "G1" ? compute::MotionMode::Linear :
                                                  static_cast<compute::MotionMode>(-1);
            // A non-G0/G1 expectation must not silently turn into a valid mode.
            expected.push_back({compute::NcInstructionKind::Motion,
                                {move.x, move.z, mode, move.transition.toStdString(), move.feed, move.rpm}});
        }
    }

    compute::NcVerifyContext context;
    context.controller = siemens ? compute::Controller::Sinumerik840Dsl : compute::Controller::AxiomaControl;
    context.setup = {setup.id.toStdString(), setup.flipped, setup.stockFrontZ, setup.jawsFrontZ,
                     setup.gripLength, setup.gripDiameter, setup.rearZ};
    context.profiled = profile.has_value();
    if (p.b("simulationBlank"))
        context.blank = compute::NcBlank{setup.stockFrontZ, -c.stockLength, c.jawsFrontZ,
                                        p.n("stockDiameter"), p.n("stockBore")};
    if (profile && !setup.flipped && c.drillDepth > 0)
        if (const auto* drill = profile->tool(profile->drilling.tool))
            context.drill = compute::NcDrillLimit{drill->number, c.drillDepth};
    context.maxX = setup.flipped && !profile ? c.targetBodyDiameter + 2 * p.n("clearanceX")
                                              : p.n("stockDiameter") + 2 * p.n("clearanceX");
    context.minZ = setup.flipped ? (profile ? setup.jawsFrontZ + 2 : 0) : -c.cutLength;
    context.maxZ = p.n("clearanceZ") + setup.stockFrontZ;
    context.rpmMax = p.n("rpmMax");
    context.configuredTools = configuredTools;
    context.expectedCuttingTools = expectedCuttingTools;
    context.expectedInstructions = expected;
    const auto verified = compute::verifyNc(std::u16string_view(text), context);

    result.errors.reserve(static_cast<qsizetype>(verified.errors.size()));
    result.moves.reserve(static_cast<qsizetype>(verified.moves.size()));
    for (const auto& message : verified.errors)
        result.errors.append(QString::fromUtf8(message.data(), static_cast<qsizetype>(message.size())));
    for (const auto& move : verified.moves)
        result.moves.append({move.x, move.z, move.mode == compute::MotionMode::Rapid ? "G0" : "G1",
                             move.line, move.physicalLine, move.tool, move.feed, move.rpm});
    result.cutMinutes = verified.cutMinutes;
    result.ok = verified.ok;
    return result;
}

static Verification verifyProgram(const QString& text, const Parameters& p, const Setup& setup,
                                  const Plan* validatedPlan)
{
    try
    {
        return verifyProgramImpl(text, p, setup, validatedPlan);
    }
    catch (const std::exception& error)
    {
        return {false, {"Не удалось проверить УП: " + QString::fromUtf8(error.what())}};
    }
}

Verification verify(const QString& text, const Parameters& p, const Setup& setup)
{
    return verifyProgram(text, p, setup, nullptr);
}

Verification verifyGenerated(const QString& text, const Parameters& p, const Plan& plan)
{
    return verifyProgram(text, p, plan.setup, &plan);
}
} // namespace pf
