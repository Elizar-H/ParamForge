void borePassMath()
{
    constexpr std::array spans{std::pair{0., 12.}, std::pair{12., 16.}, std::pair{16., 19.}, std::pair{19., 25.}};
    std::array diameters{20., 26., 20., 18.};
    const auto calculate = [&](std::size_t index, bool flipped, double nose = .4001)
    {
        return c::detail::borePassEndAt(diameters.size(), flipped, nose, .872,
            [&](std::size_t i) { return i == index; }, [&] { return spans[index]; }, [] { return 25.; },
            [&](std::size_t i) { return diameters[i]; }, [&](std::size_t i) { return spans[i]; });
    };
    const auto front = calculate(0, false);
    checkNear(front.depth, 12.401, "front virtual tip reaches beyond its shoulder");
    checkNear(front.runout, .401, "runout rounds the nose radius up to the posted micron");
    checkNear(front.availableRunout, 7., "the open pocket includes an equal land but stops at the next narrow one");

    const auto back = calculate(3, true);
    checkNear(back.depth, 6.401, "back datum inverts depth before adding identical runout");
    checkNear(back.availableRunout, 19., "the reverse traverse scans to the first open bore");
    checkNear(calculate(3, false).depth, 25.872, "front through-bore extends by rear trim allowance");
    checkNear(calculate(0, true).depth, 25., "reverse through bore must not add rear trim allowance");
    checkNear(calculate(0, false, .4).runout, .4, "a postable nose radius already on the grid must stay exact");
    checkNear(calculate(1, false).depth, 16., "a narrower next bore never invites overtravel");
    diameters[1] = 20.;
    const auto equal = calculate(0, false);
    check(equal.depth == 12. && equal.runout == 0., "an equal immediate diameter never starts runout");
    diameters[1] = 26.;

    const auto duplicate = c::detail::borePassEndAt(diameters.size(), false, .4001, 0.,
        [](std::size_t i) { return i == 0 || i == 2; }, [&] { return spans[0]; }, [] { return 25.; },
        [&](std::size_t i) { return diameters[i]; }, [&](std::size_t i) { return spans[i]; });
    checkNear(duplicate.depth, 12.401, "the first matching bore owns a legacy duplicate ID");

    int totalCalls = 0, aimCalls = 0, matchesCalls = 0;
    const auto unknown = [&](bool flipped)
    {
        return c::detail::borePassEndAt(diameters.size(), flipped, .4, .872,
            [&](std::size_t) { ++matchesCalls; return false; }, [] { return std::pair{0., 0.}; },
            [&] { ++totalCalls; return 25.; }, [&](std::size_t) { ++aimCalls; return 0.; },
            [](std::size_t) { return std::pair{0., 0.}; });
    };
    check(unknown(false).depth == 0. && unknown(true).depth == 25. && totalCalls == 1 &&
              aimCalls == 0 && matchesCalls == 8,
          "unknown ID retains the legacy direction-specific default and never checks neighbouring diameters");

    totalCalls = matchesCalls = 0;
    bool spanFailed = false;
    try
    {
        (void)c::detail::borePassEndAt(diameters.size(), true, .4, .872,
            [&](std::size_t) { ++matchesCalls; return false; },
            []() -> std::pair<double, double> { throw std::invalid_argument("selected span"); },
            [&] { ++totalCalls; return 25.; }, [&](std::size_t) { ++aimCalls; return 0.; },
            [](std::size_t) { return std::pair{0., 0.}; });
    }
    catch (const std::invalid_argument& error)
    {
        spanFailed = std::string_view(error.what()) == "selected span";
    }
    check(spanFailed && totalCalls == 0 && matchesCalls == 0 && aimCalls == 0,
          "a failing selected span is evaluated before total, search, or neighbour aims");
}
