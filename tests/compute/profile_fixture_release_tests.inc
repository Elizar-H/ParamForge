// Included by compute_tests.cpp with generation.h and the frozen STEP fixtures.
void profileFixtureRelease()
{
    const std::array fixtures{pf::fixture::sleeve28(), pf::fixture::shaft148Left()};
    // Exact binary64 values from the independent frozen Qt plan.json setup records,
    // not calculated by profileSetupFixtures or by the planner being tested.
    const std::array legacy{
        std::array<c::NcSetup, 2>{
            c::NcSetup{"010", false, 2., -0x1.0d0a3d70a3d71p+7, 25., 124., -0x1.3f0a3d70a3d71p+7},
            c::NcSetup{"020", true, 2., -91., 25., 100., -116.}},
        std::array<c::NcSetup, 2>{
            c::NcSetup{"010", false, 2., -163., 25., 62., -188.},
            c::NcSetup{"020", true, 2., -122., 25., 36., -148.}},
    };

    using Dimension = double c::NcSetup::*;
    constexpr std::array<std::pair<Dimension, std::string_view>, 5> fields{{
        {&c::NcSetup::stockFrontZ, "reject changed stock front with the same setup ID"},
        {&c::NcSetup::jawsFrontZ, "reject changed jaw position with the same setup ID"},
        {&c::NcSetup::gripLength, "reject changed clamped length with the same setup ID"},
        {&c::NcSetup::gripDiameter, "reject changed grip diameter with the same setup ID"},
        {&c::NcSetup::rearZ, "reject changed rear limit with the same setup ID"},
    }};
    for (std::size_t which = 0; which < fixtures.size(); ++which)
    {
        const auto& input = fixtures[which].input;
        check(input.model.geometry.firstEndLeft == (which == 1), "fixture test covers both initial datum orientations");
        const auto expected = c::profileSetupFixtures(input);
        check(expected == legacy[which], "both projected fixtures equal independent pre-existing Qt setup values");
        const auto approved = c::planProfile(input);
        check(approved.size() == 2 && approved[0].nc.setup == expected[0] && approved[1].nc.setup == expected[1],
              "the planner uses the same approved first and second numeric fixtures");
        if (approved.size() != 2)
            continue;

        auto renumbered = input;
        renumbered.firstSetupId = "015";
        renumbered.secondSetupId = "025";
        auto renumberedExpected = legacy[which];
        renumberedExpected[0].id = "015";
        renumberedExpected[1].id = "025";
        check(c::profileSetupFixtures(renumbered) == renumberedExpected,
              "dynamic operation numbers do not change the physical fixtures");

        for (const auto& controller : fixtures[which].expected)
        {
            const c::PreparedGenerationInput request{controller.controller, std::string(controller.heading), input};
            const auto control = c::completePrepared(request, approved);
            check(control.ok() && control.release && control.release->revision == controller.revision,
                  "unchanged retained fixtures still release the original shared NC revision");

            for (std::size_t setup = 0; setup < approved.size(); ++setup)
                for (const auto& [member, label] : fields)
                {
                    auto changed = approved;
                    auto& edited = changed[setup].nc.setup;
                    edited.*member += .125;
                    const auto rejected = c::completePrepared(request, std::move(changed));
                    check(!rejected.ok() && !rejected.release &&
                          std::ranges::any_of(rejected.errors, [](const auto& error)
                          { return error.find("Порядок или данные установов") != std::string::npos; }),
                          label);
                }
        }
    }
}
