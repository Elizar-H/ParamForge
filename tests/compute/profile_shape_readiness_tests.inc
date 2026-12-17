void profileShapeReadiness()
{
    using Reason = c::ProfileShapeReason;
    using Geometry = c::GeometryIssueReason;
    using Side = c::GeometryEdge;
    using Stage = c::ProfileShapeStage;
    using Chain = c::ProfileLandChain;

    const auto structural = [](const c::ProfileShapeIssue& issue, Reason reason,
                               std::string_view surface = {}, Side edge = Side::None)
    {
        const auto* item = std::get_if<c::ProfileShapeStructuralIssue>(&issue);
        return item && item->reason == reason && item->surfaceId == surface && item->edge == edge;
    };
    const auto geometry = [](const c::ProfileShapeIssue& issue, Geometry reason, Side edge)
    {
        const auto* item = std::get_if<c::GeometryIssue>(&issue);
        return item && item->reason == reason && item->edge == edge;
    };

    bool touchedMissing = false;
    const c::ProfileGeometry missing{{}, {{"bore", {100001.}, {100001.}, {}, {}}}, false, {}};
    const auto empty = c::profileShapeIssues(missing, [&](Chain, std::size_t)
    {
        touchedMissing = true;
        return true;
    });
    check(!touchedMissing && empty.size() == 1 && structural(empty[0], Reason::MissingOuter),
          "a missing outer profile returns before callbacks and invalid bore numerics");

    c::ProfileGeometry equalOuter{
        {{"first", {40.}, {30.}, {}, {}}, {"second", {40.}, {30.}, {}, {}}},
        {{"through", {20.}, {60.}, {}, {}}}, false, {}};
    std::vector<Stage> commits;
    std::size_t visits = 0;
    auto findingCount = 0;
    c::visitProfileShapeIssues(equalOuter, [&](Stage, const auto&) { ++findingCount; },
        [&](Chain, std::size_t) { ++visits; return false; },
        [&](Stage stage) { commits.push_back(stage); });
    check(findingCount == 0 && visits == 3 &&
              commits == std::vector{Stage::NominalChamfer, Stage::AimChamfer},
          "equal adjacent outer diameters are valid, and both clean chamfer passes complete");
    equalOuter.outer[1].id = "first";
    const auto duplicate = c::profileShapeIssues(equalOuter);
    check(duplicate.size() == 1 && structural(duplicate[0], Reason::DuplicateOrReservedSurface, "first"),
          "leftmost land owns the raw duplicate ID and the second is flagged");

    c::ProfileGeometry ordered{
        {{"front", {40.}, {10.}, {1., 0.}, {.5, 1.}}, {"od2", {30.}, {10.}, {1., .1}, {}}},
        {{"drill", {20.}, {20.}, {}, {}}}, false, {}};
    commits.clear();
    std::vector<std::pair<Stage, c::ProfileShapeIssue>> events;
    c::visitProfileShapeIssues(ordered, [&](Stage stage, const auto& issue) { events.emplace_back(stage, issue); },
        [&](Chain chain, std::size_t i) { return chain == Chain::Outer && i == 0; },
        [&](Stage stage) { commits.push_back(stage); });
    check(commits == std::vector{Stage::NominalChamfer}, "a nominal chamfer issue prevents the aimed chamfer pass");
    check(events.size() == 7, "the ordered corner emits two chamfer and five inspection messages");
    if (events.size() == 7)
    {
        check(events[0].first == Stage::NominalChamfer && geometry(events[0].second, Geometry::InvalidChamferLegs, Side::Front) &&
                  events[1].first == Stage::NominalChamfer && geometry(events[1].second, Geometry::ChamferLeavesNoFlat, Side::Front),
              "chamfer diagnostics remain front-to-back and precede all land metadata");
        check(events[2].first == Stage::Inspection && structural(events[2].second, Reason::DuplicateOrReservedSurface, "front") &&
                  structural(events[3].second, Reason::IntermediateChamfer, "front", Side::Back) &&
                  structural(events[4].second, Reason::RejectedLandMetadata, "front") &&
                  structural(events[5].second, Reason::IntermediateChamfer, "od2", Side::Front) &&
                  structural(events[6].second, Reason::DuplicateOrReservedSurface, "drill"),
              "reserved ID, intermediate edges, and injected metadata failures retain exact per-land order");
        const auto* item = std::get_if<c::ProfileShapeStructuralIssue>(&events[4].second);
        const auto at = item ? item->land : std::nullopt;
        check(at && at->chain == Chain::Outer && at->index == 0, "metadata callback issue retains owning chain and raw index");
    }

    auto callbackFailure = equalOuter;
    callbackFailure.outer[0].id = "back";
    callbackFailure.outer[1].id = "other";
    events.clear();
    bool threw = false;
    try
    {
        c::visitProfileShapeIssues(callbackFailure,
            [&](Stage stage, const auto& issue) { events.emplace_back(stage, issue); },
            [&](Chain, std::size_t) -> bool { throw std::runtime_error("metadata probe"); });
    }
    catch (const std::runtime_error& error)
    {
        threw = std::string_view(error.what()) == "metadata probe";
    }
    check(threw && events.size() == 1 && events[0].first == Stage::Inspection &&
              structural(events[0].second, Reason::DuplicateOrReservedSurface, "back"),
          "a throwing metadata provider stops later checks but earlier inspection findings are already delivered");

    const c::ProfileGeometry lateAimFailure{
        {{"f", {40.}, {10., -1., -1.}, {9., 1.}, {}},
         {"b", {100001.}, {10.}, {}, {1., .5}}},
        {}, false, {}};
    commits.clear();
    events.clear();
    threw = false;
    try
    {
        c::visitProfileShapeIssues(lateAimFailure,
            [&](Stage stage, const auto& issue) { events.emplace_back(stage, issue); }, {},
            [&](Stage stage) { commits.push_back(stage); });
    }
    catch (const std::invalid_argument&)
    {
        threw = true;
    }
    check(threw && commits == std::vector{Stage::NominalChamfer} && events.size() == 1 &&
              events[0].first == Stage::AimChamfer &&
              geometry(events[0].second, Geometry::ChamferConsumesLand, Side::Front),
          "a partial failed aim pass produces a pending finding but never signals a committed pass");
}
