#include "tolerance_math.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace pf::compute
{
double toleranceWidth(double nominal, int grade)
{
    static constexpr std::array bounds = {3., 6., 10., 18., 30., 50., 80., 120., 180., 250.};
    static constexpr int widths[10][11] = {{6, 10, 14, 25, 40, 60, 100, 140, 250, 400, 600},
                                           {8, 12, 18, 30, 48, 75, 120, 180, 300, 480, 750},
                                           {9, 15, 22, 36, 58, 90, 150, 220, 360, 580, 900},
                                           {11, 18, 27, 43, 70, 110, 180, 270, 430, 700, 1100},
                                           {13, 21, 33, 52, 84, 130, 210, 330, 520, 840, 1300},
                                           {16, 25, 39, 62, 100, 160, 250, 390, 620, 1000, 1600},
                                           {19, 30, 46, 74, 120, 190, 300, 460, 740, 1200, 1900},
                                           {22, 35, 54, 87, 140, 220, 350, 540, 870, 1400, 2200},
                                           {25, 40, 63, 100, 160, 250, 400, 630, 1000, 1600, 2500},
                                           {29, 46, 72, 115, 185, 290, 460, 720, 1150, 1850, 2900}};
    if (!std::isfinite(nominal) || nominal <= 0 || nominal > 250 || grade < 6 || grade > 16)
        throw std::invalid_argument("Стандартный допуск: размер 0…250 мм, квалитет IT6…IT16.");
    const auto row = std::lower_bound(bounds.begin(), bounds.end(), nominal) - bounds.begin();
    return widths[row][grade - 6] / 1000.;
}
std::pair<double, double> standardDeviations(double nominal, TolerancePosition position, int grade)
{
    const double width = toleranceWidth(nominal, grade);
    if (position == TolerancePosition::Hole)
        return {0, width};
    if (position == TolerancePosition::Shaft)
        return {-width, 0};
    return {-width / 2, width / 2};
}
std::pair<double, double> mediumDeviations(double nominal)
{
    const double width = nominal >= .5 && nominal <= 6     ? .1
                         : nominal > 6 && nominal <= 30    ? .2
                         : nominal > 30 && nominal <= 120  ? .3
                         : nominal > 120 && nominal <= 400 ? .5
                                                           : -1;
    if (width < 0)
        throw std::invalid_argument("Для размера нет общего допуска выбранного профиля.");
    return {-width, width};
}
} // namespace pf::compute
