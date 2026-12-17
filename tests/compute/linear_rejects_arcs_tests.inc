// The geometry-preview phase must not broaden the independent NC reader.
// This is literal controller text and an independently stated x/z plan, not emitter output.
void linearReaderRejectsArcs()
{
    using Dialect = c::Controller;
    using Kind = c::NcInstructionKind;
    using Mode = c::MotionMode;

    const std::array tools{c::NcToolSetting{2., 1.}};
    constexpr std::array cutting{2};
    const std::array intended{
        c::NcInstruction{Kind::Tool, {}, 2},
        c::NcInstruction{Kind::Motion, {100., 4., Mode::Rapid, "", {}, 0.}},
        c::NcInstruction{Kind::Motion, {90., -5., Mode::Linear, "010.01", .2, 100.}},
        c::NcInstruction{Kind::Motion, {100., 4., Mode::Rapid, "", {}, 0.}}};

    const auto literalProgram = [](Dialect controller, std::u16string_view testBlock)
    {
        const bool si = controller == Dialect::Sinumerik840Dsl;
        std::u16string wire = si
            ? u"%_N_PF_1234567890ABCDEF_010_MPF\r\n"
              u"N10 G710 G18 G90 G97 G40 G54\r"
              u"N20 DIAMON\n"
            : u"%PF_ARC_QA\r\n"
              u"N10 G21 G18 G90 G97 G40 G49 G80 G54\r"
              u"N20 G10 X1\n";
        wire += u"N30 G94\n"
                u"N40 M9\n"
                u"N50 M5\n";
        wire += si ? u"N60 T2 D1\n; geometry-offset line is unused\n"
                   : u"N60 T2 D1 M66\nN70 G43\n";
        wire += u"N80 G0 Z4\n"
                u"N90 G0 X100 Z4\n"
                u"N100 S100\n"
                u"N110 M3\n"
                u"N120 M8\n"
                u"N130 G95\n";
        wire += testBlock; // one physical line 15, numbered N140
        wire += u"\nN150 G0 X100 Z4\n"
                u"N160 G94\n"
                u"N170 M9\n"
                u"N180 M5\n"
                u"N190 M30";
        return wire;
    };

    constexpr std::array<std::u16string_view, 6> invalidBlock{
        u"N140 G02 X90 Z-5 F.2",            // unsupported CW even without arc-specific words
        u"N140 G03 X90 Z-5 F.2",            // unsupported CCW even without arc-specific words
        u"N140 G02 X90 Z-5 I-5 K-1 F.2",    // center words do not make an arc admissible
        u"N140 G03 X90 Z-5 I-5 K-1 F.2",
        u"N140 G1 X90 Z-5 I-5 F.2",         // do not ignore I on something that otherwise moves
        u"N140 G1 X90 Z-5 K-1 F.2"};        // nor ignore K independently

    for (const auto dialect : {Dialect::AxiomaControl, Dialect::Sinumerik840Dsl})
    {
        c::NcVerifyContext ctx;
        ctx.controller = dialect;
        ctx.setup = {"010", false, 0., -15., 25., 100., -20.};
        ctx.profiled = true;
        ctx.maxX = 100.;
        ctx.minZ = -20.;
        ctx.maxZ = 4.;
        ctx.rpmMax = 200.;
        ctx.configuredTools = tools;
        ctx.expectedCuttingTools = cutting;
        ctx.expectedInstructions = intended;
        const auto control = c::verifyNc(literalProgram(dialect, u"N140 G1 X90 Z-5 F.2"), ctx);
        check(control.ok && control.errors.empty() && control.moves.size() == 3,
              "unchanged linear controller control must be accepted");
        if (control.moves.size() == 3)
        {
            const auto& cut = control.moves[1];
            check(cut.line == 140 && cut.physicalLine == 15 && cut.mode == Mode::Linear &&
                  cut.tool == 2 && cut.x == 90. && cut.z == -5. && cut.feed == .2 && cut.rpm == 100.,
                  "original G1 really is a timed cut on this physical line");
        }
        checkNear(control.cutMinutes, std::sqrt(106.) / 20., "known linear cutting time");

        for (std::u16string_view block : invalidBlock)
        {
            const auto read = c::verifyNc(literalProgram(dialect, block), ctx);
            check(!read.ok && !read.errors.empty() &&
                  read.errors.front() == "Строка 15: Неподдерживаемые, повторённые или конфликтующие команды.",
                  "unsupported arc or center word has the exact physical-line rejection");
            check(std::ranges::none_of(read.moves, [](const auto& move) {return move.line == 140;}),
                  "rejected N140 cannot produce a decoded move");
            check(read.moves.size() == 2 && read.moves[0].line == 90 && read.moves[1].line == 150 &&
                  read.moves[0].mode == Mode::Rapid && read.moves[1].mode == Mode::Rapid,
                  "only original approach and park survive; no chord fallback");
            check(read.cutMinutes == 0., "rejected arc contributes no machining time");
        }
    }
}
