// Standalone regression for finite metadata in the public native verifier.
// Include after compute/nc_verify.h and call with the surrounding test helpers.
void ncVerifyContextSanity()
{
    using Kind = c::NcInstructionKind;
    using Mode = c::MotionMode;
    const std::u16string clean =
        u"%_N_PF_1234567890ABCDEF_010_MPF\r\n"
        u"N1 G710 G18 G90 G97 G40 G54\r\n"
        u"N2 DIAMON\r\n"
        u"N3 G94\r\n"
        u"N4 M9\r\n"
        u"N5 M5\r\n"
        u"N6 T1 D1\r\n"
        u"N7 G0 Z3\r\n"
        u"N8 G0 X12 Z3\r\n"
        u"N9 S80 M3\r\n"
        u"N10 M8\r\n"
        u"N11 G95\r\n"
        u"N12 G1 X11 Z-7 F0.15\r\n"
        u"N13 G0 X12 Z3\r\n"
        u"N14 G94\r\n"
        u"N15 M9\r\n"
        u"N16 M5\r\n"
        u"N17 M30";
    const std::array approved{
        c::NcInstruction{Kind::Tool, {}, 1},
        c::NcInstruction{Kind::Motion, {12., 3., Mode::Rapid, {}, {}, 0.}},
        c::NcInstruction{Kind::Motion, {11., -7., Mode::Linear, "010.01", .15, 80.}},
        c::NcInstruction{Kind::Motion, {12., 3., Mode::Rapid, {}, {}, 0.}}};
    constexpr std::array settings{c::NcToolSetting{1., 1.}};
    constexpr std::array cutters{1};

    c::NcVerifyContext context;
    context.controller = c::Controller::Sinumerik840Dsl;
    context.setup = {"010", false, 0., -12., 25., 12., -20.};
    context.maxX = 12.;
    context.minZ = -10.;
    context.maxZ = 3.;
    context.rpmMax = 80.; // Match allowed upper limit exactly; do not tighten G1 validation.
    context.configuredTools = settings;
    context.expectedCuttingTools = cutters;
    context.expectedInstructions = approved;
    const auto positive = c::verifyNc(clean, context);
    check(positive.ok && positive.moves.size() == 3 && positive.errors.empty(), "finite verifier metadata permits exact limits");

    constexpr std::array contextFields{&c::NcVerifyContext::maxX, &c::NcVerifyContext::minZ,
                                       &c::NcVerifyContext::maxZ, &c::NcVerifyContext::rpmMax};
    constexpr std::array setupFields{&c::NcSetup::stockFrontZ, &c::NcSetup::jawsFrontZ, &c::NcSetup::gripLength,
                                     &c::NcSetup::gripDiameter, &c::NcSetup::rearZ};
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    for (const double invalid : {nan, inf, -inf})
    {
        for (const auto member : contextFields)
        {
            auto bad = context;
            bad.*member = invalid;
            const auto rejected = c::verifyNc(clean, bad);
            check(!rejected.ok && !rejected.errors.empty() && rejected.moves.empty(),
                  "nonfinite envelope value is rejected before an invalid comparison can pass");
        }
        for (const auto member : setupFields)
        {
            auto bad = context;
            bad.setup.*member = invalid;
            const auto rejected = c::verifyNc(clean, bad);
            check(!rejected.ok && !rejected.errors.empty() && rejected.moves.empty(),
                  "nonfinite setup geometry cannot travel with a verified record");
        }
    }
    // A valid NC string cannot vouch for nonfinite coordinates in the approved plan.
    constexpr std::array expectedAxes{&c::NcMotion::x, &c::NcMotion::z};
    constexpr std::string_view mismatch =
        "Строка 13. Движение или режим в переходе 010.01 отличается от расчёта.";
    for (const auto axis : expectedAxes)
    {
        auto changed = approved;
        auto badPlan = context;
        badPlan.expectedInstructions = changed;
        auto& expected = changed[2].motion;
        for (const double value : {expected.*axis + .5, inf, -inf, nan})
        {
            expected.*axis = value;
            const auto rejected = c::verifyNc(clean, badPlan);
            const auto label = std::isnan(value)
                ? (axis == &c::NcMotion::x ? "reject NaN expected X" : "reject NaN expected Z")
                : "reject changed finite or infinite expected X/Z";
            check(!rejected.ok && rejected.errors.size() == 1 && rejected.errors.front() == mismatch, label);
        }
    }

    auto invalid = context;
    invalid.minZ = nan;
    const auto malformedInput = c::verifyNc(u"\u00a0\t\r\n", invalid);
    check(malformedInput.errors == std::vector<std::string>{"Пустая или слишком большая УП."},
          "blank input retains priority over invalid numeric metadata");
    const auto tooMany = c::verifyNc(std::u16string(25000, u'\n') + u"N1 G94", invalid);
    check(tooMany.errors == std::vector<std::string>{"УП содержит более 25000 строк."},
          "normalized physical line limit retains priority over invalid numeric metadata");
    invalid.controller = static_cast<c::Controller>(100);
    const auto unknown = c::verifyNc(clean, invalid);
    check(unknown.errors == std::vector<std::string>{"Неизвестный профиль ЧПУ."},
          "unknown enum keeps its existing priority and cannot fall through to AxiOMA");

    auto damaged = clean;
    const auto speed = damaged.find(u"N9 S80 M3");
    if (speed == std::u16string::npos)
        throw std::runtime_error("missing manual fixture speed line");
    damaged.insert(speed, u"!"); // physical line 10; later N10 remains correctly numbered.
    const auto syntax = c::verifyNc(damaged, context);
    check(!syntax.ok && !syntax.errors.empty() &&
          syntax.errors.front() == "Строка 10: Неподдерживаемые, повторённые или конфликтующие команды.",
          "valid typed context preserves existing malformed-block line number and diagnostic");
}
