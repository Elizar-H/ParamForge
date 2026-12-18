#include "nc_verify.h"
#include "nc_words.h"
#include "nc_circular_verification.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <charconv>
#include <cmath>
#include <limits>
#include <system_error>
#include <utility>

namespace pf::compute
{
namespace
{
// QChar::isSpace includes Unicode separators and a few ASCII/NEL controls.
// Only entirely whitespace lines can contain those non-ASCII characters.
bool unicodeSpace(char16_t ch) noexcept
{
    return (ch >= 0x0009 && ch <= 0x000d) || ch == 0x0020 || ch == 0x0085 || ch == 0x00a0 ||
           ch == 0x1680 || (ch >= 0x2000 && ch <= 0x200a) || ch == 0x2028 || ch == 0x2029 ||
           ch == 0x202f || ch == 0x205f || ch == 0x3000;
}

bool blankLine(std::u16string_view line) noexcept
{
    return std::ranges::all_of(line, unicodeSpace);
}

constexpr std::size_t maxLines = 25000;
constexpr std::size_t maxText = 1000000;
constexpr double parkTolerance = .000501;

std::vector<std::u16string_view> splitLines(std::u16string_view text)
{
    std::vector<std::u16string_view> result;
    std::size_t start = 0;
    // Treat CRLF as one delimiter and retain the empty final line, as before.
    while (result.size() <= maxLines)
    {
        const auto end = text.find_first_of(u"\r\n", start);
        if (end == std::u16string_view::npos)
        {
            result.push_back(text.substr(start));
            break;
        }
        result.push_back(text.substr(start, end - start));
        start = end + 1;
        if (text[end] == u'\r' && start < text.size() && text[start] == u'\n')
            ++start;
    }
    return result;
}

std::string_view trimAscii(std::string_view value) noexcept
{
    const auto first = value.find_first_not_of(" \t");
    if (first == std::string_view::npos)
        return {};
    return value.substr(first, value.find_last_not_of(" \t") - first + 1);
}

char upperAscii(char ch) noexcept
{
    return ch >= 'a' && ch <= 'z' ? static_cast<char>(ch - 'a' + 'A') : ch;
}

bool equalUpperAscii(std::string_view value, std::string_view upper) noexcept
{
    return value.size() == upper.size() && std::ranges::equal(value, upper, {}, upperAscii);
}

bool startsUpperAscii(std::string_view value, std::string_view upper) noexcept
{
    return value.size() >= upper.size() && equalUpperAscii(value.substr(0, upper.size()), upper);
}

std::optional<std::string> asciiLine(std::u16string_view line)
{
    std::string result;
    result.reserve(line.size());
    for (const auto ch : line)
    {
        if (ch != u'\t' && (ch < 32 || ch > 126))
            return std::nullopt;
        result.push_back(static_cast<char>(ch));
    }
    return result;
}

bool siemensHeader(std::string_view trimmed, std::string_view setup) noexcept
{
    constexpr std::string_view prefix = "%_N_PF_";
    constexpr std::string_view suffix = "_MPF";
    if (!trimmed.starts_with(prefix))
        return false;
    trimmed.remove_prefix(prefix.size());
    if (trimmed.size() < 16 ||
        !std::ranges::all_of(trimmed.substr(0, 16), [](char ch)
        { return (ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'F'); }))
        return false;
    trimmed.remove_prefix(16);
    if (trimmed == suffix)
        return true;
    if (!trimmed.starts_with('_') || !trimmed.ends_with(suffix) || trimmed.size() < 1 + suffix.size())
        return false;
    return trimmed.substr(1, trimmed.size() - 1 - suffix.size()) == setup;
}

std::optional<double> blankNumber(std::string_view text) noexcept
{
    text = trimAscii(text);
    if (text.starts_with('+'))
    {
        text.remove_prefix(1);
        if (text.starts_with('-'))
            return std::nullopt;
    }
    if (text.empty())
        return std::nullopt;
    double value = 0.;
    const auto* end = text.data() + text.size();
    // Unlike the G/M word grammar, the legacy WORKPIECE reader accepted an
    // exponent in a numeric argument; keep the two grammars distinct.
    const auto converted = std::from_chars(text.data(), end, value, std::chars_format::general);
    if (converted.ec != std::errc{} || converted.ptr != end || !std::isfinite(value))
        return std::nullopt;
    return value;
}

bool correctWorkpiece(std::string_view text, const NcBlank& blank) noexcept
{
    constexpr std::string_view prefix = "WORKPIECE(";
    if (!startsUpperAscii(text, prefix) || !text.ends_with(')'))
        return false;
    auto rest = text.substr(prefix.size(), text.size() - prefix.size() - 1);
    std::array<std::string_view, 10> arguments;
    std::size_t count = 0;
    for (;;)
    {
        if (count == arguments.size())
            return false;
        const auto comma = rest.find(',');
        arguments[count++] = trimAscii(rest.substr(0, comma));
        if (comma == std::string_view::npos)
            break;
        rest.remove_prefix(comma + 1);
    }
    const bool pipe = blank.innerDiameter > 0;
    if (count != (pipe ? 10u : 9u))
        return false;
    if (!arguments[0].empty() || !arguments[1].empty() || !arguments[2].empty() ||
        !equalUpperAscii(arguments[3], pipe ? "\"PIPE\"" : "\"CYLINDER\"") ||
        arguments[4] != (pipe ? "448" : "192"))
        return false;
    const std::array expected{blank.frontZ, blank.rearZ, blank.jawsZ, blank.outerDiameter, blank.innerDiameter};
    for (std::size_t i = 0; i < (pipe ? 5u : 4u); ++i)
    {
        const auto value = blankNumber(arguments[i + 5]);
        if (!value || !(std::abs(*value - expected[i]) < 1.e-8))
            return false;
    }
    return true;
}

std::optional<std::string> uncommented(std::string_view original)
{
    std::string code;
    code.reserve(original.size());
    std::size_t depth = 0;
    bool commentError = false;
    for (std::size_t i = 0; i < original.size(); ++i)
    {
        const auto ch = original[i];
        if (depth == 0 && (ch == ';' || (ch == '/' && i + 1 < original.size() && original[i + 1] == '/')))
            break;
        if (ch == '(')
        {
            commentError |= depth != 0;
            ++depth;
        }
        else if (ch == ')')
        {
            if (depth == 0)
                commentError = true;
            else
                --depth;
        }
        else if (depth == 0)
            code.push_back(upperAscii(ch));
    }
    if (depth || commentError)
        return std::nullopt;
    return code;
}

constexpr std::array requiredSinumerik{710, 18, 90, 97, 40, 54};
constexpr std::array requiredAxioma{21, 18, 90, 97, 40, 49, 80, 54};

bool requiredSeen(const std::bitset<711>& recorded, bool siemens)
{
    const auto seen = [&](int g) { return recorded.test(static_cast<std::size_t>(g)); };
    return siemens ? std::ranges::all_of(requiredSinumerik, seen) : std::ranges::all_of(requiredAxioma, seen);
}

// Keep the legacy word grammar closed. Only a planned quarter fillet, in
// its exact place after a full linear cut, enters the independent arc reader.
std::optional<arc_verify::VerifiedArc> verifyCircularMotion(
    const NcVerifyContext& context, const NcMotion& prior, const NcMotion& expected,
    const arc_verify::Epoch& epoch, const arc_verify::Modes& modes, int lastN,
    std::size_t physicalLine, std::string_view previous, std::string_view current)
{
    namespace av = arc_verify;
    constexpr double ticks = 20000.;
    const auto bounded = [](double value) { return std::abs(value) <= 50000.; };
    if (!context.profiled || prior.mode != MotionMode::Linear || prior.transition != expected.transition ||
        !bounded(context.minZ) || !bounded(context.maxZ) || !bounded(context.maxX / 2) ||
        !bounded(prior.x / 2) || !bounded(prior.z) || !bounded(expected.x / 2) || !bounded(expected.z) ||
        !expected.feed || !bounded(*expected.feed) || !ncInteger(context.rpmMax) ||
        lastN < 0 || lastN > std::numeric_limits<int>::max() - 10)
        return {};
    const auto point = [=](const NcMotion& m) -> av::Point
    {
        return {std::llround(m.z * ticks), std::llround(m.x * ticks / 2)};
    };
    const auto a = point(prior), b = point(expected);
    const bool bore = expected.mode == MotionMode::BoreArc;
    if (a.z <= b.z || bore != expected.center.has_value() || (!bore && a.z - b.z != b.r - a.r))
        return {};
    av::Point center{a.z, b.r};
    if (bore)
    {
        const auto& c = *expected.center;
        if (!bounded(c.z) || !bounded(c.r))
            return {};
        center = {std::llround(c.z * ticks), std::llround(c.r * ticks)};
        if (center.z / ticks != c.z || center.r / ticks != c.r ||
            center.z >= a.z || center.z <= b.z || center.r >= a.r || center.r >= b.r)
            return {};
    }
    const auto dialect = context.controller == Controller::AxiomaControl ? av::Dialect::Axioma67014RelativeIK
                                                                       : av::Dialect::Siemens840Dsl491RelativeIK;
    const av::Context state{dialect, epoch, modes,
                            {std::llround(context.minZ * ticks), std::llround(context.maxZ * ticks), 0,
                             std::llround(context.maxX * ticks / 2)}, static_cast<int>(context.rpmMax)};
    const av::WireLine first{previous, physicalLine - 1, epoch}, block{current, physicalLine, epoch};
    const av::Reference reference{a, b, center, bore ? av::Sense::Ccw : av::Sense::Cw, av::Extent::Minor,
                                  std::llround(*expected.feed * 10000), lastN + 10, expected.transition, epoch};
    const auto checked = av::verifyCandidateArcs(state, first, {&block, 1}, {&reference, 1});
    if (checked.failure || checked.arcs.size() != 1)
        return {};
    return checked.arcs.front();
}
} // namespace

NcVerification verifyNc(std::u16string_view text, const NcVerifyContext& context)
{
    NcVerification result;
    const auto fail = [&](std::string message)
    {
        if (result.errors.size() < 100)
            result.errors.push_back(std::move(message));
    };
    if (text.size() > maxText || blankLine(text))
    {
        fail("Пустая или слишком большая УП.");
        return result;
    }
    const bool siemens = context.controller == Controller::Sinumerik840Dsl;
    if (!siemens && context.controller != Controller::AxiomaControl)
    {
        fail("Неизвестный профиль ЧПУ.");
        return result;
    }
    const auto lines = splitLines(text);
    if (lines.size() > maxLines)
    {
        fail("УП содержит более 25000 строк.");
        return result;
    }

    // The text/controller/line-count diagnostics above retain their ordering.
    // The standalone entry point must not let NaN disable a physical comparison.
    const auto& setup = context.setup;
    if (!std::isfinite(setup.stockFrontZ) || !std::isfinite(setup.jawsFrontZ) ||
        !std::isfinite(setup.gripLength) || !std::isfinite(setup.gripDiameter) || !std::isfinite(setup.rearZ))
    {
        fail("Некорректный установ УП.");
        return result;
    }
    if (!std::isfinite(context.maxX) || !std::isfinite(context.minZ) || !std::isfinite(context.maxZ) ||
        !std::isfinite(context.rpmMax))
    {
        fail("Для проверки нужны конечные границы установа и ограничение оборотов.");
        return result;
    }

    std::vector<const NcMotion*> planned;
    for (const auto& instruction : context.expectedInstructions)
        if (instruction.kind == NcInstructionKind::Motion)
            planned.push_back(&instruction.motion);
    std::uint64_t toolEpoch = 0;
    std::bitset<711> preparation;
    std::vector<int> cuttingTools;
    int lastN = -1, tool = 0, corrector = 0, feedMode = 0;
    std::optional<double> rpm, feed, xState, zState;
    const auto parked = [&]
    {
        return xState && zState && std::abs(*xState - context.maxX) <= parkTolerance &&
               std::abs(*zState - context.maxZ) <= parkTolerance;
    };
    const auto configuredTool = [&](double t, double d)
    {
        return std::ranges::any_of(context.configuredTools, [=](const NcToolSetting& setting)
        { return setting.tool == t && setting.corrector == d; });
    };
    // Public callers use validated plan data. The conversion range still must
    // not rely on an arbitrary supplied context not fitting an int.
    const auto fitsInt = [](double n)
    {
        return n >= std::numeric_limits<int>::min() && n <= std::numeric_limits<int>::max();
    };
    bool spindle = false, coolant = false, coolantOff = false, stopped = false, ended = false, header = false,
         diameter = false, compensation = false, afterTool = false, blankDefined = false;
    for (std::size_t index = 0; index < lines.size(); ++index)
    {
        const auto original = lines[index];
        if (blankLine(original))
            continue;
        const int physicalLine = static_cast<int>(index + 1);
        const std::string label = "Строка " + std::to_string(physicalLine) + ": ";
        const auto ascii = asciiLine(original);
        if (!ascii)
        {
            fail(label + "В УП допустимы только ASCII-символы.");
            continue;
        }
        const auto trimmed = trimAscii(*ascii);
        if (trimmed.starts_with('%'))
        {
            if ((siemens && !siemensHeader(trimmed, context.setup.id)) || header || lastN != -1 || ended ||
                trimAscii(trimmed.substr(1)).empty())
                fail(label + "Некорректный заголовок программы.");
            else
                header = true;
            continue;
        }
        if (startsUpperAscii(trimmed, "WORKPIECE"))
        {
            const bool valid = siemens && context.blank && !context.setup.flipped && !ended && !blankDefined &&
                               tool == 0 && result.moves.empty() && preparation.test(54) &&
                               correctWorkpiece(trimmed, *context.blank);
            if (!valid)
                fail(label + "WORKPIECE должен задавать заготовку " + context.setup.id +
                     " после G54, с расчётными размерами и вылетом.");
            blankDefined = true;
            continue;
        }
        const auto normalized = uncommented(*ascii);
        if (!normalized)
        {
            fail(label + "Незакрытый или вложенный комментарий.");
            continue;
        }
        auto code = trimAscii(*normalized);
        if (code.empty())
            continue;
        if (!header && !siemens)
            fail(label + "Нет заголовка программы.");
        if (ended)
        {
            fail(label + "Команды после M30 недопустимы.");
            continue;
        }

        const auto cursor = result.moves.size();
        if (cursor < planned.size() && (planned[cursor]->mode == MotionMode::ShoulderFillet ||
                                        planned[cursor]->mode == MotionMode::BoreArc))
        {
            if (!cursor || !index || result.moves.back().physicalLine != physicalLine - 1 ||
                result.moves.back().mode != MotionMode::Linear || afterTool || !configuredTool(tool, corrector) ||
                !compensation || !requiredSeen(preparation, siemens) || !rpm || !ncInteger(*rpm))
            {
                fail(label + "Для дуги нужен предшествующий линейный проход и настроенный инструмент.");
                continue;
            }
            const auto prior = asciiLine(lines[index - 1]);
            const arc_verify::Epoch active{setup.id, toolEpoch, tool, corrector, static_cast<int>(*rpm)};
            const arc_verify::Modes modes{preparation.test(siemens ? 710 : 21), preparation.test(18),
                preparation.test(90), diameter, preparation.test(54), preparation.test(40), feedMode == 95, spindle, coolant};
            const auto arc = verifyCircularMotion(context, *planned[cursor - 1], *planned[cursor], active, modes, lastN,
                                          index + 1, prior.value_or(""), *ascii);
            if (!arc)
            {
                fail(label + "Круговой ход или режим не соответствуют расчёту и выбранной системе ЧПУ.");
                continue;
            }
            lastN = arc->logicalN;
            xState = arc->to.r / 10000.;
            zState = arc->to.z / 20000.;
            feed = arc->feedQTicks / 10000.;
            result.cutMinutes += arc->cutMinutes;
            result.moves.push_back({*xState, *zState, planned[cursor]->mode, lastN, physicalLine, tool, feed, rpm,
                                    NcParsedCircle{arc->center.z / 20000., arc->center.r / 20000., arc->signedSweepRadians}});
            continue;
        }
        const bool diameterCommand = siemens && code.ends_with(" DIAMON");
        if (diameterCommand)
        {
            code.remove_suffix(7);
            code = trimAscii(code);
        }
        const auto words = parseNcWords(code, context.controller);
        bool invalid = words.invalid;
        const auto n = words.word('N').value_or(-1);
        if (!ncInteger(n) || n < 0 || n <= lastN)
            invalid = true;
        else
            lastN = static_cast<int>(n);
        if (invalid)
        {
            fail(label + "Неподдерживаемые, повторённые или конфликтующие команды.");
            continue;
        }
        if (diameterCommand)
        {
            if (!words.g.empty() || !words.m.empty() || words.scalarCount() != 1)
                fail(label + "DIAMON должен быть отдельным кадром.");
            else
                diameter = true;
            continue;
        }
        if (words.hasG(10))
        {
            if (words.g.size() != 1 || !words.m.empty() || words.scalarCount() != 2 || words.word('X').value_or(0) != 1)
                fail(label + "Требуется отдельный G10 X1.");
            else
                diameter = true;
            continue;
        }
        // Lexing accepts only known G codes, whose greatest value is G710.
        for (const auto g : words.g)
            preparation.set(static_cast<std::size_t>(g));

        if (words.hasG(94) || words.hasG(95))
        {
            const int next = words.hasG(95) ? 95 : 94;
            if (feedMode != next)
                feed.reset();
            feedMode = next;
            if (next == 95 && (!rpm || *rpm <= 0 || !spindle))
                fail(label + "Перед G95 нужны S > 0 и M3.");
        }
        const auto declaredFeed = words.word('F');
        if (declaredFeed)
        {
            feed = declaredFeed;
            if (*feed <= 0)
                fail(label + "Подача F должна быть положительной.");
        }
        if (const auto speed = words.word('S'))
        {
            rpm = speed;
            if (!ncInteger(*rpm) || *rpm <= 0 || *rpm > context.rpmMax)
                fail(label + "Некорректные обороты S.");
        }
        const auto selectedTool = words.word('T'), selectedCorrector = words.word('D');
        const bool toolChange = words.toolChange(context.controller);
        if ((selectedTool || selectedCorrector) && !toolChange)
            fail(label + "T/D задаются при смене инструмента.");
        if (words.hasM(8))
        {
            coolant = true;
            coolantOff = false;
        }
        if (words.hasM(9))
        {
            coolant = false;
            coolantOff = true;
        }
        if (words.hasM(5))
        {
            if (feedMode != 94)
                fail(label + "Перед M5 требуется G94.");
            spindle = false;
            stopped = true;
        }
        if (toolChange)
        {
            if (spindle || !stopped || feedMode != 94 || coolant || !coolantOff)
                fail(label + "Смена инструмента требует G94, M9 и M5.");
            if (tool != 0 && !parked())
                fail(label + "Перед сменой инструмента нужен расчётный отвод по X и Z.");
            const double t = selectedTool.value_or(0), d = selectedCorrector.value_or(0);
            if (!configuredTool(t, d) || !fitsInt(t) || !fitsInt(d))
            {
                fail(label + "T/D не соответствуют инструментам в технологии.");
                continue;
            }
            ++toolEpoch;
            tool = static_cast<int>(t);
            corrector = static_cast<int>(d);
            compensation = siemens;
            afterTool = true;
            xState.reset();
            zState.reset();
        }
        if (words.hasG(49))
            compensation = false;
        if (words.hasG(43))
        {
            if (!configuredTool(tool, corrector))
                fail(label + "G43 требует выбранного инструмента с настроенным корректором.");
            compensation = true;
        }
        if (words.hasM(3))
        {
            if (!rpm || *rpm <= 0)
                fail(label + "M3 требует S > 0.");
            spindle = true;
            stopped = false;
        }
        const auto tokenX = words.word('X'), tokenZ = words.word('Z');
        const auto motion = words.motion();
        if (!motion && (tokenX || tokenZ))
            fail(label + "Координаты требуют явного G0/G1.");
        if (motion)
        {
            if (!requiredSeen(preparation, siemens) || !diameter)
                fail(label + "Не заданы подготовительные команды и диаметральный режим.");
            const bool rapid = words.hasG(0);
            if (!configuredTool(tool, corrector) || !compensation)
                fail(label + "До движения нужен инструмент с корректором.");
            if (afterTool && !zState && rapid && words.g.size() == 1 && words.m.empty() &&
                words.scalarCount() == 2 && tokenZ && !tokenX)
            {
                if (std::abs(*tokenZ - context.maxZ) > parkTolerance)
                    fail(label + "После смены инструмента сначала требуется выход по Z перед торцом.");
                // X is still unknown after the offset change, so this is not
                // yet a movement with both coordinates.
                zState = tokenZ;
                continue;
            }
            if (!tokenX || !tokenZ)
            {
                fail(label + "Каждое движение задаёт X и Z.");
                continue;
            }
            const double x = *tokenX, z = *tokenZ;
            // Only the drill point on the axis may cross the parting plane.
            const bool atTip = context.drill && context.drill->tool == tool && !rapid && x == 0 &&
                               xState && *xState == 0 && std::abs(z + context.drill->depth) < parkTolerance;
            if (x < -parkTolerance || x > context.maxX + parkTolerance ||
                (z < context.minZ - parkTolerance && !atTip) || z > context.maxZ + parkTolerance)
                fail(label + "Координаты выходят за границы установа.");
            if (result.moves.empty() &&
                (!rapid || std::abs(x - context.maxX) > parkTolerance || std::abs(z - context.maxZ) > parkTolerance))
                fail(label + "Неверная первая расчётная точка.");
            if (afterTool && (!rapid || !zState || std::abs(z - context.maxZ) > parkTolerance))
                fail(label + "После смены инструмента сначала требуется отдельный G0 по Z перед торцом.");
            if (!rapid)
            {
                if (cuttingTools.empty() || cuttingTools.back() != tool)
                    cuttingTools.push_back(tool);
                if (!spindle || !coolant || feedMode != 95 || !rpm || !feed || *rpm <= 0 || *feed <= 0 ||
                    !ncInteger(*rpm) || !declaredFeed)
                    fail(label + "G1 требует M3, M8, G95, целые S > 0 и явную F > 0.");
                if (xState && zState && rpm && feed && *rpm > 0 && *feed > 0)
                    result.cutMinutes += std::hypot((x - *xState) / 2, z - *zState) / (*feed * *rpm);
            }
            result.moves.push_back({x, z, rapid ? MotionMode::Rapid : MotionMode::Linear,
                                    static_cast<int>(n), physicalLine, tool, feed, rpm});
            xState = x;
            zState = z;
            afterTool = false;
        }
        if (words.hasM(30))
        {
            if (spindle || !stopped || feedMode != 94 || coolant || !coolantOff)
                fail(label + "Перед M30 требуются G94, M9 и M5.");
            if (!parked())
                fail(label + "Перед M30 нужен расчётный отвод по X и Z.");
            ended = true;
        }
    }

    if (!header && !siemens)
        fail("Нет заголовка программы.");
    if (siemens && context.blank && !context.setup.flipped && !blankDefined)
        fail("Нет определения заготовки WORKPIECE для " + context.setup.id + ".");
    if (result.moves.empty())
        fail("Нет поддерживаемых перемещений.");
    std::size_t i = 0;
    int expectedTool = 0;
    bool mismatch = false;
    for (const auto& instruction : context.expectedInstructions)
    {
        if (instruction.kind == NcInstructionKind::Tool)
            expectedTool = instruction.tool;
        if (instruction.kind != NcInstructionKind::Motion)
            continue;
        const auto& expected = instruction.motion;
        if (i < result.moves.size())
        {
            const auto& actual = result.moves[i];
            const bool sameCut = expected.mode == MotionMode::Rapid ||
                (actual.feed && actual.rpm && expected.feed && std::abs(*actual.feed - *expected.feed) <= 1.e-9 &&
                 std::abs(*actual.rpm - expected.rpm) <= 1.e-9);
            // The expected side is an independently prepared plan. Do not
            // round or canonicalize text with the emitter during verification.
            // Require agreement on both axes: NaN must not pass a coordinate comparison.
            const bool samePosition = std::abs(actual.x - expected.x) <= 1.e-9 &&
                                      std::abs(actual.z - expected.z) <= 1.e-9;
            if (actual.tool != expectedTool || actual.mode != expected.mode || !samePosition || !sameCut)
            {
                const auto location = expected.transition.empty() ? std::string("подходе или отводе") :
                                                                    "переходе " + expected.transition;
                fail("Строка " + std::to_string(actual.physicalLine) + ". Движение или режим в " +
                     location + " отличается от расчёта.");
                mismatch = true;
                break;
            }
        }
        ++i;
    }
    if (!mismatch && i != result.moves.size())
        fail("Число перемещений не совпадает с расчётным планом.");
    if (!std::ranges::equal(cuttingTools, context.expectedCuttingTools))
        fail(context.profiled ? "Инструменты рабочих подач не совпадают с сохранённым маршрутом."
             : context.setup.flipped
                 ? "Торцевание " + context.setup.id + " должно выполняться заданным наружным резцом."
                 : "Инструменты рабочих подач " + context.setup.id +
                       " должны идти в порядке обработки: буртик, тело, растачивание.");
    if (!ended)
        fail("Нет завершающей команды M30.");
    if (!std::isfinite(result.cutMinutes))
        fail("Неконечное время G1.");
    result.ok = result.errors.empty();
    return result;
}
} // namespace pf::compute
