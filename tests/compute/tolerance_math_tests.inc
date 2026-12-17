void toleranceMath()
{
    using Position = c::TolerancePosition;
    const double inf = std::numeric_limits<double>::infinity();
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const auto checkInvalid = [](auto&& call, std::string_view expected)
    {
        try
        {
            call();
        }
        catch (const std::invalid_argument& error)
        {
            check(std::string_view(error.what()) == expected, "original tolerance failure message");
            return;
        }
        check(false, "tolerance input outside the supported range must fail");
    };
    constexpr std::string_view gradeError = "Стандартный допуск: размер 0…250 мм, квалитет IT6…IT16.";
    constexpr std::string_view mediumError = "Для размера нет общего допуска выбранного профиля.";

    // Lower grades and upper grades cross every table row at the same nominal cuts.
    constexpr std::array boundary = {3., 6., 10., 18., 30., 50., 80., 120., 180., 250.};
    constexpr std::array it6 = {.006, .008, .009, .011, .013, .016, .019, .022, .025, .029};
    constexpr std::array it16 = {.600, .750, .900, 1.100, 1.300, 1.600, 1.900, 2.200, 2.500, 2.900};
    for (std::size_t i = 0; i < boundary.size(); ++i)
    {
        const auto at = boundary[i];
        check(c::toleranceWidth(at, 6) == it6[i], "IT6 exactly at inclusive upper bound");
        check(c::toleranceWidth(std::nextafter(at, 0.), 16) == it16[i], "IT16 immediately below row bound");
        if (i + 1 < boundary.size())
        {
            const auto above = std::nextafter(at, inf);
            check(c::toleranceWidth(above, 6) == it6[i + 1], "IT6 immediately above row bound");
            check(c::toleranceWidth(above, 16) == it16[i + 1], "IT16 immediately above row bound");
        }
    }
    checkNear(c::toleranceWidth(47.3, 11), .160, "example bore width within 30 to 50 mm");
    checkNear(c::toleranceWidth(28., 7), .021, "example half-width from odd number of micrometres");
    checkNear(c::toleranceWidth(120., 14), .870, "120 mm belongs to the preceding grade row");
    checkNear(c::toleranceWidth(.001, 9), .025, "computation permits any strictly positive nominal");

    const auto hole = c::standardDeviations(28., Position::Hole, 7);
    check(hole == std::pair{0., .021} && !std::signbit(hole.first), "H stays wholly on positive side");
    const auto shaft = c::standardDeviations(28., Position::Shaft, 7);
    check(shaft == std::pair{-.021, 0.} && !std::signbit(shaft.second), "h stays wholly on negative side");
    for (const auto position : {Position::SymmetricHole, Position::SymmetricShaft, Position::Standard})
        check(c::standardDeviations(28., position, 7) == std::pair{-.0105, .0105},
              "symmetric offsets preserve half a micrometre");

    for (const auto nominal : {0., -.001, 250.001, std::nextafter(250., inf), nan, inf, -inf})
        checkInvalid([&] { (void)c::toleranceWidth(nominal, 7); }, gradeError);
    for (const auto grade : {-1, 5, 17, 100})
        checkInvalid([&] { (void)c::standardDeviations(28., Position::Hole, grade); }, gradeError);

    constexpr std::array mBoundary = {6., 30., 120., 400.};
    constexpr std::array mWidth = {.1, .2, .3, .5};
    check(c::mediumDeviations(.5) == std::pair{-.1, .1}, "medium starts at exactly 0.5 mm");
    for (std::size_t i = 0; i < mBoundary.size(); ++i)
    {
        check(c::mediumDeviations(mBoundary[i]) == std::pair{-mWidth[i], mWidth[i]},
              "medium range includes upper axial limit");
        if (i + 1 < mBoundary.size())
            check(c::mediumDeviations(std::nextafter(mBoundary[i], inf)) == std::pair{-mWidth[i + 1], mWidth[i + 1]},
                  "medium steps only after its upper limit");
    }
    for (const auto nominal : {0., std::nextafter(.5, 0.), std::nextafter(400., inf), nan, inf, -inf})
        checkInvalid([&] { (void)c::mediumDeviations(nominal); }, mediumError);
}
