#include "verifier.h"
#include "native_plan_adapter.h"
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

static QString verificationInputBlocker(const Parameters& p, const Setup& setup)
{
    for (const auto& f : fields())
    {
        const auto value = p.n(f.key);
        if (!std::isfinite(value) || std::abs(value) > 10000)
            return "Для проверки нужны конечные параметры в рабочем диапазоне.";
    }
    const auto controller = p.s("controller");
    if (controller != "sinumerik840dsl" && controller != "axioma")
        return "Неизвестный профиль ЧПУ.";
    if (!finiteSetup(setup) || setup.id != operationNumber(p, setup.flipped ? "020" : "010"))
        return "Некорректный установ УП.";
    return {};
}

static std::optional<TurningProfile> verificationProfile(const Parameters& p)
{
    return hasProfile(p) ? std::optional<TurningProfile>(profileOf(p)) : std::nullopt;
}

static QString verificationLegacyBlocker(const Parameters& p, const Calculations& c, const Setup& setup, bool profiled)
{
    if (profiled || setup.flipped)
        return {};
    if (c.cutLength > p.n("boringOverhang") - 5 + 1e-8)
        return "Глубина обработки превышает доступный вылет расточной оправки.";
    if (p.n("stockBore") < boringTool(p).minBore || c.clearIn < boringTool(p).minBore)
        return "Отверстие с учётом отвода меньше допустимого для выбранной оправки.";
    return {};
}

static QString verificationException(const std::exception& error)
{
    return "Не удалось проверить УП: " + QString::fromUtf8(error.what());
}

QString preparedVerificationBlocker(const Parameters& p, const Calculations& c, const Plan& plan)
{
    try
    {
        if (const auto blocker = verificationInputBlocker(p, plan.setup); !blocker.isEmpty())
            return blocker;
        // Parse an existing profile just as verifyGenerated does, so a malformed
        // saved record cannot slip through the native release path.
        const auto profile = verificationProfile(p);
        return verificationLegacyBlocker(p, c, plan.setup, profile.has_value());
    }
    catch (const std::exception& error)
    {
        return verificationException(error);
    }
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
    if (const auto blocker = verificationInputBlocker(p, setup); !blocker.isEmpty())
    {
        fail(blocker);
        return finish();
    }
    const bool siemens = p.s("controller") == "sinumerik840dsl";
    const auto profile = verificationProfile(p);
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
    if (const auto blocker = verificationLegacyBlocker(p, c, setup, profile.has_value()); !blocker.isEmpty())
    {
        fail(blocker);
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
                              move.mode == "G2" ? compute::MotionMode::ShoulderFillet :
                              move.mode == "G3" ? compute::MotionMode::BoreArc :
                                                  static_cast<compute::MotionMode>(-1);
            // An unsupported expectation must not silently turn into a valid mode.
            expected.push_back({compute::NcInstructionKind::Motion,
                                {move.x, move.z, mode, move.transition.toStdString(), move.feed, move.rpm, move.center}});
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
        result.moves.append(desktopParsedMove(move));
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
        return {false, {verificationException(error)}};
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
