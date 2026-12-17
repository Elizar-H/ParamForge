// Included by compute_tests.cpp after compute/nc_post.h and compute/sha256.h.
// These are byte/semantic regression oracles, not machine or simulator tests.
void ncPostWire()
{
    const auto shaHex = [](std::string_view data) { return c::sha256Hex(c::sha256(data)); };
    check(shaHex("abc") == "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD",
          "SHA-256 standard abc vector");
    check(shaHex({}) == "E3B0C44298FC1C149AFBF4C8996FB92427AE41E4649B934CA495991B7852B855",
          "SHA-256 standard empty vector");

    // Independent known answers (hashlib): exercise exact padding/block boundaries.
    constexpr std::pair<int, std::string_view> padding[] = {
        {55, "463EB28E72F82E0A96C0A4CC53690C571281131F672AA229E0D45AE59B598B59"},
        {56, "DA2AE4D6B36748F2A318F23E7AB1DFDF45ACDC9D049BD80E59DE82A60895F562"},
        {63, "29AF2686FD53374A36B0846694CC342177E428D1647515F078784D69CDB9E488"},
        {64, "FDEAB9ACF3710362BD2658CDC9A29E8F9C757FCF9811603A8C447CD1D9151108"},
        {65, "4BFD2C8B6F1EEC7A2AFEB48B934EE4B2694182027E6D0FC075074F2FABB31781"}};
    for (const auto& [length, expected] : padding)
    {
        std::string data;
        for (int i = 0; i < length; ++i)
            data.push_back(static_cast<char>(i));
        check(shaHex(data) == expected, "one-shot SHA padding boundary, with embedded NUL");
        c::Sha256 stream;
        stream.update(std::string_view(data).substr(0, 17));
        check(stream.digest() == c::sha256(std::string_view(data).substr(0, 17)), "snapshot while SHA streaming");
        stream.update(std::string_view(data).substr(17));
        check(c::sha256Hex(stream.digest()) == expected, "SHA streaming across padding boundary");
    }
    constexpr std::string_view preimage =
        "6:axioma26:PARAMFORGE 4.0.0 - V-AUDIT3:0156:(Ø)\r\n3:02532:(Задний торец 🧪)\r\n";
    check(preimage.size() == 90 &&
          shaHex(preimage) == "81FC3557BA5E23761A1C6AA4F0973A850655375F0B5A907CDBADB99D4CB60870",
          "revision framing counts UTF-8 bytes, not Unicode characters, and includes CRLF");

    const auto fixture = [](bool flipped, bool solid)
    {
        using Kind = c::NcInstructionKind;
        c::NcPlan p;
        p.setup.id = flipped ? "025" : "015";
        p.setup.flipped = flipped;
        p.setup.stockFrontZ = 1.25;
        p.profileSummary = "AUDIT - Втулка Ø 🧪";
        if (!flipped)
            p.blank = c::NcBlank{1.25, -83.625, -49.5, 72., solid ? 0. : 12.5};
        const auto id = p.setup.id + ".01";
        p.transitionIds = {id};
        const c::NcMotion rapid{75.3125, -0., c::MotionMode::Rapid};
        const c::NcMotion cut{75.125, -.5, c::MotionMode::Linear, id, .125, 280.};
        p.instructions = {
            {Kind::Prepare}, {Kind::Diameter}, {Kind::Tool, {}, 2, 0., {}, 3},
            {Kind::GeometryOffset}, {Kind::ApproachFront, {}, 0, 3.125},
            {Kind::Comment, {}, 0, 0., "TR " + id + " AUDIT"},
            {Kind::Motion, rapid}, {Kind::FeedPerRevolution}, {Kind::Speed, {}, 0, 280.},
            {Kind::Motion, cut}, {Kind::CoolantOff}, {Kind::Stop}, {Kind::End}};
        return p;
    };
    const auto onlyCrlf = [](std::string_view text)
    {
        for (std::size_t i = 0; i < text.size(); ++i)
            if ((text[i] == '\r' && (i + 1 >= text.size() || text[i + 1] != '\n')) ||
                (text[i] == '\n' && (i == 0 || text[i - 1] != '\r')))
                return false;
        return text.ends_with("\r\n");
    };
    constexpr auto axioma = c::Controller::AxiomaControl;
    constexpr auto sinumerik = c::Controller::Sinumerik840Dsl;
    constexpr std::string_view heading = "PARAMFORGE 4.0.0 - V-WIRE-AUDIT";
    const c::NcDisplayTargets targets{2.};
    struct WireCase
    {
        c::Controller controller;
        bool solid;
        std::string_view revision, first, second;
    };
    // Byte and revision oracles pinned against the previously tested Qt emitter.
    constexpr WireCase wire[] = {
        {axioma, false, "A8BC7BE2443BA3CF",
         "496D82C4BEAF88BA0B201E6D8F21DE32623BCF06A5AB57D96B6B0D3ABAFFCC28",
         "DD95702BF841F107CF6DC375CDA32E13816C14C2CFD2B8CFF1FFD93BE3F0A6D8"},
        {sinumerik, false, "9E447171360823A0",
         "5C4B4F8DFD5A31F2F9FEB2AC2439C781171EF45B7B22B57BFB8C84669E2D9644",
         "C61C8AD6DA72CFA8345DBD2DE07789262E58687E07A8BA4BB7D024E79E2F8585"},
        {sinumerik, true, "E025E3916E98D72F",
         "A419EABA1A31331BB7E9832B6F5D8AE32B45D3BC74E5D8A706D85F7E52373753",
         "6389BC5B8CB45865846B8B011A98F74E41E36B98C1DB1B35F142DB56952A40D9"}};
    for (const auto& row : wire)
    {
        std::array<c::NcPlan, 2> plans{fixture(false, row.solid), fixture(true, row.solid)};
        const auto posted = c::postprocess(row.controller, heading, plans, targets);
        check(posted.revision == row.revision && posted.programs.size() == plans.size(),
              "both dynamic setups share their original revision");
        if (posted.programs.size() != plans.size())
            continue;
        check(shaHex(posted.programs[0].text) == row.first && shaHex(posted.programs[1].text) == row.second,
              "full NC bytes unchanged in each original controller and stock form");
        const bool siemens = row.controller == sinumerik;
        for (std::size_t i = 0; i < plans.size(); ++i)
        {
            const auto& p = posted.programs[i];
            const auto name = "PF_" + posted.revision + "_" + plans[i].setup.id;
            check(p.setupId == plans[i].setup.id && p.name == name &&
                  p.fileName == (siemens ? name + ".MPF" : "УП_" + p.setupId + ".nc"),
                  "dynamic setup code reaches logical name and expected filename");
            check(onlyCrlf(p.text), "all NC lines including the final one end in CRLF");
            check(p.moves.size() == 2 && p.moves.front().line == (siemens ? 50 : 60) &&
                  p.moves.back().line == (siemens ? 80 : 90) && !p.moves.front().motion.feed &&
                  p.moves.back().motion.feed == .125 && p.moves.back().motion.rpm == 280.,
                  "logical N links ignore comments, simulation stock and omitted geometry offset");
            check(p.transitionBlocks == std::vector<std::vector<int>>{{siemens ? 80 : 90}},
                  "transition layout binds only scoped motion, not safe approach/parking");
        }
        std::swap(plans[0], plans[1]);
        check(c::postprocess(row.controller, heading, plans, targets).revision != row.revision,
              "different setup order changes the paired revision");
    }

    const std::array<c::NcPlan, 2> plans{fixture(false, false), fixture(true, false)};
    const auto good = c::postprocess(axioma, heading, plans, targets);
    const auto checkAtomicRejection = [&](auto mutate, std::string_view label)
    {
        auto changed = plans;
        auto controller = axioma;
        mutate(changed, controller);
        auto previous = good;
        bool rejected = false;
        try { previous = c::postprocess(controller, heading, changed, targets); }
        catch (const std::invalid_argument&) { rejected = true; }
        check(rejected && previous == good, label);
    };
    checkAtomicRejection([](auto&, auto& profile) { profile = static_cast<c::Controller>(19); },
                         "unknown controller cannot publish a partial result");
    checkAtomicRejection([](auto& p, auto&) { p[1].setup.id = p[0].setup.id; },
                         "duplicate second setup keeps both original programs");
    checkAtomicRejection([](auto& p, auto&) { p[1].instructions[0].kind = static_cast<c::NcInstructionKind>(99); },
                         "unknown instruction in second setup keeps both original programs");
    checkAtomicRejection([](auto& p, auto&) { p[1].instructions[6].motion.mode = static_cast<c::MotionMode>(77); },
                         "unknown motion in second setup keeps both original programs");
    checkAtomicRejection([](auto& p, auto&) { p[1].instructions[9].motion.transition.clear(); },
                         "unbound cutting motion in second setup keeps both original programs");
    checkAtomicRejection([](auto& p, auto&) { p[1].transitionIds.push_back(p[1].transitionIds.front()); },
                         "duplicate transition in second setup keeps both original programs");
    checkAtomicRejection([](auto& p, auto&) { p[1].instructions[5].text += "\n"; },
                         "multiline comment is rejected before emitting anything");
    checkAtomicRejection([](auto& p, auto&) { p[1].instructions[9].motion.x = std::numeric_limits<double>::quiet_NaN(); },
                         "nonfinite operand in second setup keeps both original programs");
}
