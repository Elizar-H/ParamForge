// Included by compute_tests.cpp after compute/nc_verify.h, inside its anonymous namespace.
void ncVerifyModal()
{
    // These frames and independent intended motions are written here by hand.
    // Neither the production emitter nor a previously decoded fixture is used.
    const std::u16string ax =
        u"%PF_VERIFY_QA\r\n"
        u"\u00a0\t\r"
        u"N10 G21 G18 G90 G97 G40 G49 G80 G54\n"
        u"N20 G10 X1\n"
        u"N30 G94\n"
        u"N40 M9\n"
        u"N50 M5\n"
        u"N60 T2 D1 M66\n"
        u"N70 G43\n"
        u"N80 G0 Z4\n"
        u"N90 G0 X100 Z4\n"
        u"N100 S100 (ascii comment)\n"
        u"N110 M3\n"
        u"N120 M8\n"
        u"N130 G95\n"
        u"N140 G1 X90 Z-5 F.2\n"
        u"N150 G0 X100 Z4\n"
        u"N160 G94\n"
        u"N170 M9\n"
        u"N180 M5\n"
        u"N190 M30";
    const std::u16string si =
        u"%_N_PF_1234567890ABCDEF_010_MPF\r\n"
        u"N10 G710 G18 G90 G97 G40 G54\r"
        u"WoRkPiEcE(,,,\"pipe\",448,+0e0,-2e1,-15,100,20)\n"
        u"\u2028\t\n"
        u"N20 DIAMON\n"
        u"N30 G94\n"
        u"N40 M9\n"
        u"N50 M5\n"
        u"N60 T2 D1\n"
        u"N80 G0 Z4\n"
        u"N90 G0 X100 Z4\n"
        u"N100 S100 // ascii comment\n"
        u"N110 M3\n"
        u"N120 M8\n"
        u"N130 G95\n"
        u"N140 G1 X90 Z-5 F.2\n"
        u"N150 G0 X100 Z4\n"
        u"N160 G94\n"
        u"N170 M9\n"
        u"N180 M5\n"
        u"N190 M30";

    using Kind = c::NcInstructionKind;
    using Mode = c::MotionMode;
    const std::array instructions{
        c::NcInstruction{Kind::Tool, {}, 2},
        c::NcInstruction{Kind::Motion, {100., 4., Mode::Rapid, "", {}, 0.}},
        c::NcInstruction{Kind::Motion, {90., -5., Mode::Linear, "010.01", .2, 100.}},
        c::NcInstruction{Kind::Motion, {100., 4., Mode::Rapid, "", {}, 0.}}};
    const std::array tools{c::NcToolSetting{2., 1.}};
    constexpr std::array cutting{2};
    c::NcVerifyContext context;
    context.controller = c::Controller::AxiomaControl;
    context.setup = {"010", false, 0., -15., 25., 100., -20.};
    context.profiled = true;
    context.maxX = 100.;
    context.minZ = -20.;
    context.maxZ = 4.;
    context.rpmMax = 200.;
    context.configuredTools = tools;
    context.expectedCuttingTools = cutting;
    context.expectedInstructions = instructions;

    const auto have = [](const c::NcVerification& candidate, std::string_view error)
    {
        return std::ranges::any_of(candidate.errors, [&](const auto& message) { return message.find(error) != std::string::npos; });
    };
    const auto alter = [](std::u16string text, std::u16string_view before, std::u16string_view after)
    {
        const auto where = text.find(before);
        if (where == std::u16string::npos)
            throw std::runtime_error("invalid independent fixture mutation");
        text.replace(where, before.size(), after);
        return text;
    };
    const auto checkSample = [&](std::u16string_view source, const c::NcVerifyContext& checkedContext)
    {
        const auto result = c::verifyNc(source, checkedContext);
        check(result.ok && result.errors.empty() && result.moves.size() == 3, "handwritten valid controller program");
        if (result.moves.size() == 3)
        {
            const auto& first = result.moves[0];
            const auto& cut = result.moves[1];
            check(first.line == 90 && first.physicalLine == 11 && first.mode == Mode::Rapid && first.tool == 2 &&
                  first.x == 100. && first.z == 4. && !first.feed && !first.rpm,
                  "relative physical line and modal state after the preliminary Z-only approach");
            check(cut.line == 140 && cut.physicalLine == 16 && cut.mode == Mode::Linear && cut.tool == 2 &&
                  cut.x == 90. && cut.z == -5. && cut.feed == .2 && cut.rpm == 100.,
                  "explicit G1 reconstructs independently expected geometry, feed, and speed");
        }
        checkNear(result.cutMinutes, std::sqrt(106.) / 20., "G1 time uses change in X radius, not diameter");
    };
    checkSample(ax, context);
    const auto malformed = c::verifyNc(alter(alter(ax, u"N100 S100", u"N100 @S100"),
                                             u"N110 M3", u"N100 M3"), context);
    check(!malformed.ok && malformed.errors.size() >= 2 &&
          malformed.errors[0].starts_with("Строка 12: Неподдерживаемые") &&
          malformed.errors[1].starts_with("Строка 13: Неподдерживаемые"),
          "a usable N advances order even on the malformed preceding physical line");
    const auto park = c::verifyNc(alter(ax, u"N150 G0 X100 Z4", u"N150 G0 X100 Z3"), context);
    check(!park.ok && have(park, "Строка 21: Перед M30 нужен расчётный отвод по X и Z.") &&
          have(park, "Строка 17. Движение или режим"), "reject park loss and report both line types");
    const auto feed = c::verifyNc(alter(ax, u"F.2", u"F.25"), context);
    check(!feed.ok && have(feed, "Строка 16. Движение или режим в переходе 010.01 отличается от расчёта."),
          "a syntactically valid changed feed still fails the independently computed plan");
    const auto unicode = c::verifyNc(alter(ax, u"(ascii comment)", u"; \u0416"), context);
    check(!unicode.ok && have(unicode, "Строка 12: В УП допустимы только ASCII-символы."),
          "non-ASCII even after the comment marker is rejected; whitespace-only Unicode lines are accepted");
    const auto comment = c::verifyNc(alter(ax, u"(ascii comment)", u"(nested(comment))"), context);
    check(!comment.ok && have(comment, "Строка 12: Незакрытый или вложенный комментарий."),
          "nested comment loses the complete block before lexical processing");

    context.controller = c::Controller::Sinumerik840Dsl;
    context.blank = c::NcBlank{0., -20., -15., 100., 20.};
    checkSample(si, context);
    const auto wrongStock = c::verifyNc(alter(si, u"+0e0", u"+-0e0"), context);
    check(!wrongStock.ok && have(wrongStock, "Строка 3: WORKPIECE должен задавать заготовку 010") &&
          !have(wrongStock, "Нет определения заготовки WORKPIECE"), "seen but invalid blank keeps legacy error order");
    const auto wrongHeader = c::verifyNc(alter(si, u"_010_MPF", u"_020_MPF"), context);
    check(!wrongHeader.ok && have(wrongHeader, "Строка 1: Некорректный заголовок программы."),
          "header ties an explicit suffix to the selected setup");
    check(c::verifyNc(alter(si, u"_010_MPF", u"_MPF"), context).ok, "old optional setup suffix is still supported");

    const auto missingBlank = c::verifyNc(alter(si, u"WoRkPiEcE(,,,\"pipe\",448,+0e0,-2e1,-15,100,20)", u""), context);
    check(!missingBlank.ok && have(missingBlank, "Нет определения заготовки WORKPIECE для 010."),
          "simulation blank is mandatory in the intended first SINUMERIK setup");
    const auto tooMany = c::verifyNc(std::u16string(25000, u'\n') + u"N1 G94", context);
    const auto exactlyLines = c::verifyNc(std::u16string(24999, u'\n') + u"N1 G94", context);
    check(tooMany.errors == std::vector<std::string>{"УП содержит более 25000 строк."} &&
          !have(exactlyLines, "более 25000 строк"), "line bound is inclusive and retains empty lines");
    const auto tooLong = c::verifyNc(std::u16string(1000000, u' ') + u"N", context);
    check(tooLong.errors == std::vector<std::string>{"Пустая или слишком большая УП."}, "UTF-16 input bound");
    std::u16string repeated;
    for (int i = 0; i < 120; ++i)
        repeated += u"(nested(comment))\r\n";
    check(c::verifyNc(repeated, context).errors.size() == 100, "diagnostic counter retains the original cap");
}
