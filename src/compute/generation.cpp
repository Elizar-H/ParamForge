#include "generation.h"
#include <array>
#include <charconv>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <type_traits>
#include <utility>

namespace pf::compute
{
namespace
{
// Valid UTF-8 from native wire text; malformed bytes are replacement
// characters and will therefore also fail the verifier's ASCII check.
std::u16string utf16(std::string_view wire)
{
    std::u16string text;
    text.reserve(wire.size());
    for (std::size_t i = 0; i < wire.size();)
    {
        const auto b = static_cast<unsigned char>(wire[i]);
        if (b < 0x80)
        {
            text.push_back(static_cast<char16_t>(b));
            ++i;
            continue;
        }
        const std::size_t width = b >= 0xc2 && b <= 0xdf ? 2 :
                                  b >= 0xe0 && b <= 0xef ? 3 :
                                  b >= 0xf0 && b <= 0xf4 ? 4 : 0;
        unsigned code = width ? b & (0x7fu >> width) : 0;
        bool valid = width && width <= wire.size() - i;
        for (std::size_t n = 1; valid && n < width; ++n)
        {
            const auto byte = static_cast<unsigned char>(wire[i + n]);
            valid = (byte & 0xc0) == 0x80;
            code = (code << 6) | (byte & 0x3f);
        }
        valid = valid && code >= (width == 2 ? 0x80u : width == 3 ? 0x800u : 0x10000u) &&
                code <= 0x10ffff && !(code >= 0xd800 && code <= 0xdfff);
        if (!valid)
        {
            text.push_back(u'\ufffd');
            ++i;
        }
        else
        {
            i += width;
            if (code <= 0xffff)
                text.push_back(static_cast<char16_t>(code));
            else
            {
                code -= 0x10000;
                text.push_back(static_cast<char16_t>(0xd800 + (code >> 10)));
                text.push_back(static_cast<char16_t>(0xdc00 + (code & 0x3ff)));
            }
        }
    }
    return text;
}

NcDisplayTargets display(const LegacySleeveInput& p)
{
    const auto& c = p.stock;
    return {0., c.targetFlangeDiameter, c.targetBoreDiameter, c.targetCounterboreDiameter, c.targetLength,
            c.targetCounterboreDepth};
}
NcDisplayTargets display(const ProfilePlanInput& p)
{
    const auto& c = p.stock;
    return {c.drillDepth, c.targetFlangeDiameter, c.targetBoreDiameter, 0., c.targetLength, 0.};
}

int toolNumber(std::string_view printed)
{
    if (printed.size() < 2)
        return 0;
    int number = 0;
    const auto result = std::from_chars(printed.data() + 1, printed.data() + printed.size(), number);
    return result.ec == std::errc{} && result.ptr == printed.data() + printed.size() ? number : 0;
}

template<class TurningInput>
NcVerification checkedWire(Controller controller, const TurningInput& p, const PlannedSetup& plan,
                           const NcPostedProgram& posted)
{
    constexpr bool profiled = std::is_same_v<TurningInput, ProfilePlanInput>;
    const auto& c = p.stock;
    const bool flipped = plan.nc.setup.flipped;
    std::vector<NcToolSetting> tools;
    std::vector<int> cuttingTools;
    NcVerifyContext context;
    context.controller = controller;
    context.setup = plan.nc.setup;
    context.profiled = profiled;
    if (p.simulationBlank)
        context.blank = NcBlank{context.setup.stockFrontZ, -c.stockLength, c.jawsFrontZ, p.stockDiameter, p.stockBore};
    if constexpr (profiled)
    {
        tools.reserve(p.model.tools.size());
        for (const auto& tool : p.model.tools)
            tools.push_back({static_cast<double>(tool.number), static_cast<double>(tool.corrector)});
        for (const auto& transition : plan.transitions)
        {
            const auto number = toolNumber(transition.tool);
            if (cuttingTools.empty() || cuttingTools.back() != number)
                cuttingTools.push_back(number);
        }
        if (!flipped && c.drillDepth > 0)
            if (const auto* drill = p.model.tool(p.model.drilling.tool))
                context.drill = NcDrillLimit{drill->number, c.drillDepth};
    }
    else
    {
        const auto add = [&](const LegacySleeveTool& tool)
        {
            tools.push_back({static_cast<double>(tool.number), static_cast<double>(tool.corrector)});
        };
        add(p.outer);
        cuttingTools.push_back(p.outer.number);
        if (!flipped)
        {
            add(p.body);
            add(p.boring);
            cuttingTools.insert(cuttingTools.end(), {p.body.number, p.outer.number, p.boring.number});
        }
    }
    context.maxX = (flipped && !profiled ? c.targetBodyDiameter : p.stockDiameter) + 2 * p.clearanceX;
    context.minZ = flipped ? (profiled ? context.setup.jawsFrontZ + 2 : 0.) : -c.cutLength;
    context.maxZ = p.clearanceZ + context.setup.stockFrontZ;
    context.rpmMax = p.rpmMax;
    context.configuredTools = tools;
    context.expectedCuttingTools = cuttingTools;
    context.expectedInstructions = plan.nc.instructions;
    const auto text = utf16(posted.text);
    return verifyNc(text, context);
}
} // namespace

PreparedGeneration completePrepared(const PreparedGenerationInput& request, std::vector<PlannedSetup> plans)
{
    PreparedGeneration result;
    try
    {
        if (plans.size() != 2)
            throw std::invalid_argument("Для выпуска нужны оба расчётных установа.");
        const auto& first = plans[0].nc.setup;
        const auto& second = plans[1].nc.setup;
        if (first.id.empty() || second.id.empty() || first.id == second.id)
            throw std::invalid_argument("Установ УП без номера или с повторяющимся номером.");
        const bool setupMatches = std::visit([&](const auto& p) {
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(p)>, LegacySleeveInput>)
                return first == p.first && second == p.second;
            else
            {
                const auto fixtures = profileSetupFixtures(p);
                return first == fixtures[0] && second == fixtures[1];
            }
        }, request.turning);
        if (first.flipped || !second.flipped || !setupMatches)
            throw std::invalid_argument("Порядок или данные установов не совпадают с расчётным заданием.");
        // Postprocess takes a contiguous view; return the owned plans for independent replay.
        std::array wirePlans{std::move(plans[0].nc), std::move(plans[1].nc)};
        auto posted = postprocess(request.controller, request.legacyHeading, wirePlans,
                                  std::visit([](const auto& p) { return display(p); }, request.turning));
        for (std::size_t i = 0; i < wirePlans.size(); ++i)
            plans[i].nc = std::move(wirePlans[i]);
        VerifiedGeneration checked;
        checked.revision = std::move(posted.revision);
        checked.operations.reserve(plans.size());
        for (std::size_t i = 0; i < plans.size(); ++i)
        {
            auto& plan = plans[i];
            auto& program = posted.programs[i];
            auto actual = std::visit([&](const auto& p) { return checkedWire(request.controller, p, plan, program); },
                                     request.turning);
            for (const auto& message : actual.errors)
                result.errors.push_back(program.setupId + ": " + message);
            if (program.moves.size() != actual.moves.size())
                result.errors.emplace_back("Разбор УП восстановил другое число движений.");
            else
                for (std::size_t index = 0; index < program.moves.size(); ++index)
                {
                    const auto& a = program.moves[index];
                    const auto& b = actual.moves[index];
                    const auto& m = a.motion;
                    if (std::abs(m.x - b.x) > 1.e-9 || std::abs(m.z - b.z) > 1.e-9 || m.mode != b.mode ||
                        a.line != b.line ||
                        (m.mode == MotionMode::Linear && (!m.feed || !b.feed || !b.rpm ||
                           std::abs(*m.feed - *b.feed) > 1.e-9 || std::abs(m.rpm - *b.rpm) > 1.e-9)))
                    {
                        result.errors.emplace_back("Движения расчётного плана и сформированной УП различаются.");
                        break;
                    }
                }
            double plannedTime = 0;
            for (const auto& transition : plan.transitions)
            {
                if (!std::isfinite(transition.cutMinutes) || transition.cutMinutes < 0)
                {
                    plannedTime = std::numeric_limits<double>::quiet_NaN();
                    break;
                }
                plannedTime += transition.cutMinutes;
            }
            if (!std::isfinite(plannedTime) || !std::isfinite(actual.cutMinutes) ||
                std::abs(plannedTime - actual.cutMinutes) > 1.e-9)
                result.errors.emplace_back("Время G1 плана и УП различается.");
            checked.cutMinutes += actual.cutMinutes;
            checked.operations.push_back({std::move(plan), std::move(program), std::move(actual)});
        }
        if (result.errors.empty())
            result.release = std::move(checked);
    }
    catch (const std::exception& error)
    {
        result.errors.emplace_back(error.what());
    }
    return result;
}

PreparedGeneration generatePrepared(const PreparedGenerationInput& request)
{
    try
    {
        auto plans = std::visit([](const auto& input) -> std::vector<PlannedSetup> {
            if constexpr (std::is_same_v<std::remove_cvref_t<decltype(input)>, LegacySleeveInput>)
            {
                std::vector<PlannedSetup> sleevePlans;
                sleevePlans.reserve(2);
                sleevePlans.push_back(planFirstSleeveSetup(input));
                sleevePlans.push_back(planSecondSleeveSetup(input));
                return sleevePlans;
            }
            else
                return planProfile(input);
        }, request.turning);
        return completePrepared(request, std::move(plans));
    }
    catch (const std::exception& error)
    {
        return {{error.what()}, std::nullopt};
    }
}
} // namespace pf::compute
