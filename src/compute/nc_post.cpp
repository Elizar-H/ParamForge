#include "nc_post.h"
#include "nc_circular_candidate.h"
#include "sha256.h"
#include "wire_number.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace pf::compute
{
namespace
{
std::string_view controllerKey(Controller controller)
{
    switch (controller)
    {
    case Controller::AxiomaControl:
        return "axioma";
    case Controller::Sinumerik840Dsl:
        return "sinumerik840dsl";
    }
    throw std::invalid_argument("Неизвестный профиль ЧПУ.");
}

std::string_view motionCode(MotionMode mode)
{
    switch (mode)
    {
    case MotionMode::Rapid:
        return "G0";
    case MotionMode::Linear:
        return "G1";
    case MotionMode::ShoulderFillet:
    case MotionMode::BoreArc:
        break; // Requires an explicit center and a preceding full G1.
    }
    throw std::invalid_argument("Неподдерживаемый режим движения в плане обработки.");
}

void requireFinite(double value)
{
    if (!std::isfinite(value))
        throw std::invalid_argument("В плане УП есть недопустимое числовое значение.");
}

std::string ncNumber(double value)
{
    requireFinite(value);
    return number(value);
}

void appendLine(std::string& text, std::string_view line)
{
    text += line;
    text += "\r\n";
}

void appendComment(std::string& text, std::string_view line, bool siemens)
{
    if (line.find_first_of(std::string_view{"\r\n\0", 3}) != std::string_view::npos ||
        (!siemens && line.find_first_of("()") != std::string_view::npos))
        throw std::invalid_argument("Недопустимый разделитель в комментарии УП.");
    text += siemens ? "; " : "(";
    text += line;
    text += siemens ? "\r\n" : ")\r\n";
}

bool safeSetupId(std::string_view id)
{
    return std::ranges::all_of(id, [](char ch) {
        return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
               ch == '_' || ch == '-';
    });
}

void addField(Sha256& hash, std::string_view bytes)
{
    hash.update(std::to_string(bytes.size()) + ':');
    hash.update(bytes);
}

void appendBlank(std::string& text, const NcBlank& blank)
{
    // Bits 6, 7 and 8: rear Z, machining Z and inner diameter are absolute.
    const auto innerDiameter = ncNumber(blank.innerDiameter);
    const bool pipe = blank.innerDiameter > 0;
    auto line = std::string("WORKPIECE(,,,") + (pipe ? "\"PIPE\",448," : "\"CYLINDER\",192,") +
                ncNumber(blank.frontZ) + "," + ncNumber(blank.rearZ) + "," + ncNumber(blank.jawsZ) + "," +
                ncNumber(blank.outerDiameter);
    if (pipe)
        line += "," + innerDiameter;
    line += ')';
    appendLine(text, line);
}

std::string circularBlock(bool siemens, const ArcPostEpoch& epoch, const NcMotion* prior, const NcMotion& move)
{
    if (!prior || prior->mode != MotionMode::Linear || prior->transition != move.transition ||
        !move.feed || move.feed != prior->feed || move.rpm != epoch.rpm || move.rpm != prior->rpm)
        throw std::invalid_argument("Перед дугой нужен линейный проход тем же инструментом и с тем же режимом.");
    const auto from = exactXzTickPoint(prior->z, prior->x / 2), to = exactXzTickPoint(move.z, move.x / 2);
    const bool bore = move.mode == MotionMode::BoreArc;
    if (!from || !to || from->z <= to->z || bore != move.center.has_value() ||
        (!bore && from->z - to->z != to->r - from->r))
        throw std::invalid_argument("Проверьте координаты начала и конца дуги.");
    auto center = XzTickPoint{from->z, to->r};
    if (bore)
    {
        const auto c = exactXzTickPoint(move.center->z, move.center->r);
        if (!c || c->z >= from->z || c->z <= to->z || c->r >= from->r || c->r >= to->r)
            throw std::invalid_argument("Проверьте положение центра внутренней дуги.");
        center = *c;
    }
    const auto dialect = siemens ? XzArcContract::Siemens840Dsl491RelativeIK : XzArcContract::Axioma67014RelativeIK;
    const QualifiedArcPostState state{dialect, epoch, ArcPostStart{*from, *from, epoch}};
    const NcCircularCut cut{*from, *to, center, bore ? ArcSense::Ccw : ArcSense::Cw, ArcExtent::Minor,
                            move.transition, *move.feed, epoch.rpm};
    auto block = encodeCandidateCircularBlock(state, cut);
    if (auto* encoded = std::get_if<ArcCandidateBlock>(&block))
        return std::move(encoded->words);
    throw std::invalid_argument("Невозможно точно записать дугу в выбранной системе ЧПУ.");
}

NcPostedProgram programBody(const NcPlan& plan, const NcDisplayTargets& c, bool siemens)
{
    NcPostedProgram p;
    p.setupId = plan.setup.id;
    const auto comment = [&](std::string_view text) { appendComment(p.text, text, siemens); };
    comment("NOT VERIFIED ON A MACHINE");
    comment(std::string(siemens ? "SINUMERIK 840D SL" : "AXIOMA CONTROL") +
            " - MM - X DIAMETER - OPERATION " + plan.setup.id);
    comment(plan.profileSummary.empty() ? "TOOL OFFSETS: VIRTUAL SHARP TIP - NOSE R0.4"
            : c.drillDepth > 0 && !plan.setup.flipped ? "TURNING: VIRTUAL SHARP TIP - DRILL: Z AT POINT"
                                                      : "TOOL OFFSETS: VIRTUAL SHARP TIP - SEE OPERATION CARD");
    if (plan.setup.flipped)
    {
        comment("MANUAL PARTING AND RECLAMP BEFORE THIS PROGRAM");
        comment("G54 Z0 = FINISHED BACK FACE; RAW FACE Z+" + ncNumber(plan.setup.stockFrontZ));
    }
    if (!plan.profileSummary.empty())
        comment(plan.profileSummary);
    else if (!plan.setup.flipped)
        comment("TARGETS D " + ncNumber(c.targetFlangeDiameter) + " d " + ncNumber(c.targetBoreDiameter) +
                " d2 " + ncNumber(c.targetCounterboreDiameter) + " L " + ncNumber(c.targetLength) +
                " h " + ncNumber(c.targetCounterboreDepth));

    p.transitionBlocks.resize(plan.transitionIds.size());
    std::unordered_map<std::string_view, std::size_t> transitionIndex;
    transitionIndex.reserve(plan.transitionIds.size());
    for (std::size_t i = 0; i < plan.transitionIds.size(); ++i)
    {
        const std::string_view id = plan.transitionIds[i];
        if (id.empty() || !transitionIndex.emplace(id, i).second)
            throw std::invalid_argument("Переход УП без номера или с повторяющимся номером.");
    }

    int n = 0;
    ArcPostEpoch epoch{plan.setup.id};
    const NcMotion* previous = nullptr;
    for (const auto& i : plan.instructions)
    {
        std::string code;
        switch (i.kind)
        {
        case NcInstructionKind::Comment:
            comment(i.text);
            continue;
        case NcInstructionKind::Prepare:
            code = siemens ? "G710 G18 G90 G97 G40 G54" : "G21 G18 G90 G97 G40 G49 G80 G54";
            break;
        case NcInstructionKind::Diameter:
            code = siemens ? "DIAMON" : "G10 X1";
            break;
        case NcInstructionKind::CoolantOff:
            code = "M9";
            break;
        case NcInstructionKind::Stop:
            code = "M5";
            break;
        case NcInstructionKind::Tool:
            epoch = {plan.setup.id, epoch.coordinateEpoch + 1, i.tool, i.corrector, 0};
            code = "T" + std::to_string(i.tool) + " D" + std::to_string(i.corrector) + (siemens ? "" : " M66");
            break;
        case NcInstructionKind::GeometryOffset:
            if (siemens)
                continue;
            code = "G43";
            break;
        case NcInstructionKind::CoolantOn:
            code = "M8";
            break;
        case NcInstructionKind::ApproachFront:
            code = "G0 Z" + ncNumber(i.value);
            break;
        case NcInstructionKind::Speed:
            epoch.rpm = i.value > 0 && i.value <= std::numeric_limits<int>::max() ? static_cast<int>(i.value) : 0;
            code = "S" + ncNumber(i.value) + " M3";
            break;
        case NcInstructionKind::FeedPerRevolution:
            code = "G95";
            break;
        case NcInstructionKind::FeedPerMinute:
            code = "G94";
            break;
        case NcInstructionKind::End:
            code = "M30";
            break;
        case NcInstructionKind::Motion:
            requireFinite(i.motion.rpm);
            if (i.motion.mode == MotionMode::ShoulderFillet || i.motion.mode == MotionMode::BoreArc)
            {
                code = circularBlock(siemens, epoch, previous, i.motion);
                break;
            }
            code = std::string(motionCode(i.motion.mode)) + " X" + ncNumber(i.motion.x) + " Z" +
                   ncNumber(i.motion.z);
            if (i.motion.feed)
                code += " F" + ncNumber(*i.motion.feed);
            break;
        default:
            throw std::invalid_argument("Неподдерживаемая команда в плане обработки.");
        }
        previous = i.kind == NcInstructionKind::Motion ? &i.motion : nullptr;
        if (n > std::numeric_limits<int>::max() - 10)
            throw std::invalid_argument("Слишком много блоков для нумерации УП.");
        n += 10;
        appendLine(p.text, "N" + std::to_string(n) + " " + code);
        if (siemens && i.kind == NcInstructionKind::Prepare && plan.blank)
            appendBlank(p.text, *plan.blank);

        if (i.kind == NcInstructionKind::Motion)
        {
            p.moves.push_back({i.motion, n});
            // Only unscoped rapids are permitted to lack a transition.
            if (i.motion.transition.empty() && i.motion.mode == MotionMode::Rapid)
                continue;
            const auto step = transitionIndex.find(i.motion.transition);
            if (step == transitionIndex.end())
                throw std::invalid_argument("Перемещение УП ссылается на отсутствующий переход.");
            p.transitionBlocks[step->second].push_back(n);
        }
    }
    return p;
}
} // namespace

NcPostResult postprocess(Controller controller, std::string_view legacyHeading, std::span<const NcPlan> plans,
                         const NcDisplayTargets& targets)
{
    const auto key = controllerKey(controller);
    const bool siemens = controller == Controller::Sinumerik840Dsl;
    if (plans.empty())
        throw std::invalid_argument("В плане нет установов для выпуска УП.");
    if (legacyHeading.empty())
        throw std::invalid_argument("Отсутствует заголовок УП.");
    requireFinite(targets.drillDepth);

    Sha256 hash;
    addField(hash, key);
    addField(hash, legacyHeading);
    NcPostResult result;
    result.programs.reserve(plans.size());
    std::unordered_set<std::string_view> setupIds;
    setupIds.reserve(plans.size());
    for (const auto& plan : plans)
    {
        if (plan.setup.id.empty() || !setupIds.emplace(plan.setup.id).second)
            throw std::invalid_argument("Установ УП без номера или с повторяющимся номером.");
        if (!safeSetupId(plan.setup.id))
            throw std::invalid_argument("Недопустимый номер установа УП.");
        if (plan.instructions.empty())
            throw std::invalid_argument("В установе нет команд для выпуска УП.");
        auto program = programBody(plan, targets, siemens);
        addField(hash, program.setupId);
        addField(hash, program.text);
        result.programs.push_back(std::move(program));
    }

    // The shared revision hashes the bodies, not their revision-bearing prefixes.
    result.revision = sha256Hex(hash.digest()).substr(0, 16);
    const auto label = std::string(legacyHeading) + " - NC REV " + result.revision;
    for (auto& p : result.programs)
    {
        p.name = "PF_" + result.revision + "_" + p.setupId;
        p.fileName = siemens ? p.name + ".MPF" : "УП_" + p.setupId + ".nc";
        std::string header;
        if (!siemens)
            appendLine(header, "% " + p.name);
        appendComment(header, label, siemens);
        p.text.insert(0, header);
    }
    return result;
}
} // namespace pf::compute
