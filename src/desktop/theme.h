#pragma once
#include <QColor>
#include <QRect>
#include <QString>

class QPainter;
class QRectF;

namespace pf::ui
{
inline constexpr int ControlCornerRadius = 3;
inline constexpr int StateStripeGap = 4;
bool dark();
QColor ink();
QColor muted();
QColor border();
QColor paper();
QColor selection();
void initializeWidgetStyle();
void applyTheme(const QString& preference);
int interfaceFontSize();
void setInterfaceFontSize(int points);
enum class Accent { Navi, Orange };
Accent accentPreference();
void setAccentPreference(Accent accent);
QColor accentSwatch(Accent accent, bool darkTheme);
QColor rapidColor();
QColor feedColor();
QColor contourColor();
QColor accentColor();
void paintDisclosureArrow(QPainter&, QPointF center, qreal degrees, const QColor& idle, bool active);
QColor inactiveStripeColor();
QRect rowIndicatorRect(const QRect& row);
void paintStateStripe(QPainter&, QRectF, Qt::Edge, const QColor&);
} // namespace pf::ui
