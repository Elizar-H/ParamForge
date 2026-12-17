void preparedTimingGuards()
{
    const auto fixture = pf::fixture::sleeve28();
    const auto approved = c::planProfile(fixture.input);
    check(approved.size() == 2 &&
          !approved.front().transitions.empty(), "timing consistency fixture has retained transitions");
    if (approved.size() != 2 || approved.front().transitions.empty())
        return;
    for (const auto& wire : fixture.expected)
    {
        const c::PreparedGenerationInput request{wire.controller, std::string(wire.heading), fixture.input};
        for (const double malformed : {-1., std::numeric_limits<double>::quiet_NaN(),
                                       std::numeric_limits<double>::infinity()})
        {
            auto changed = approved;
            changed.front().transitions.front().cutMinutes = malformed;
            const auto checked = c::completePrepared(request, std::move(changed));
            check(!checked.ok() && !checked.release &&
                  std::ranges::any_of(checked.errors, [](const auto& message) {
                      return message.find("Время G1 плана и УП различается") != std::string::npos;
                  }), "invalid retained timing never publishes a nominally valid wire");
        }
    }
}
