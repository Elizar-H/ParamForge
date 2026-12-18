#include "part_3d.h"
#include "core/geometry.h"
#include "compute/meridian_profile.h"
#include "compute/shoulder_fillet.h"
#include "drawing.h"
#include "theme.h"
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QOpenGLPaintDevice>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>
#include <QWheelEvent>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <utility>

namespace pf::ui
{
namespace
{
constexpr float viewHalfSpan = 1.24f;

qreal viewUnitsPerPixel(QSize viewport)
{
    return 2. * viewHalfSpan / std::max(1, std::min(viewport.width(), viewport.height()));
}

QQuaternion orbit(QPointF start, QPointF delta, QSize viewport)
{
    // One drag across the short side is a half turn, even at the edge.
    // The signed distance from the pivot to the drag line adds a gentle
    // roll for tangential drags without taking over a horizontal orbit.
    const auto length = std::hypot(delta.x(), delta.y());
    if (length < .001)
        return {};
    const auto span = std::max(1, std::min(viewport.width(), viewport.height()));
    const auto dx = delta.x() / length, dy = delta.y() / length;
    const auto offset = (start.y() * dx - start.x() * dy) / span;
    const auto roll = std::copysign(std::clamp((std::abs(offset) - .12) * 1.65, 0., .65), offset);
    return QQuaternion::fromAxisAndAngle(QVector3D(float(dy), float(dx), float(roll)).normalized(),
                                         float(180. * length / span));
}

constexpr qreal labelRadius = 9.;
constexpr qreal cubeHalfSide = 7.;
constexpr qreal axisLength = 44.;

QPointF projected(QVector3D v)
{
    return {v.x(), -v.y()};
}
} // namespace

void ViewAxes::turn(const QQuaternion& rotation)
{
    // The mesh uses (Z, X, Y). Keep the exact basis of the part even when two
    // endpoints project to the same pixel. Only occlusion depends on depth.
    const auto view = rotation.normalized();
    directions = {view.rotatedVector({0, 1, 0}), view.rotatedVector({0, 0, 1}), view.rotatedVector({1, 0, 0})};
    std::sort(depthOrder.begin(), depthOrder.end(), [this](Qt::Axis a, Qt::Axis b)
    {
        return directions[a].z() < directions[b].z();
    });
}

QPointF ViewAxes::tip(Qt::Axis axis) const
{
    return projected(directions[axis]) * axisLength;
}

QPolygonF ViewAxes::face(int axis) const
{
    const auto n = directions[axis].z() < 0 ? -directions[axis] : directions[axis];
    const auto u = directions[(axis + 1) % 3], v = directions[(axis + 2) % 3];
    QPolygonF polygon;
    for (const auto vertex : {n - u - v, n + u - v, n + u + v, n - u + v})
        polygon << projected(vertex) * cubeHalfSide;
    return polygon;
}

std::optional<ViewAxes::Target> ViewAxes::hit(QPointF offset) const
{
    // Pick the visible disc first. Its extra hit margin must not cover an
    // exposed piece of a second disc.
    for (qreal radius : {labelRadius, labelRadius + 2.5})
        for (auto i = depthOrder.rbegin(); i != depthOrder.rend(); ++i)
            if (QLineF(offset, tip(*i)).length() <= radius)
                return Target{*i, false, directions[*i].z() > .99999f};
    if (QPointF::dotProduct(offset, offset) < 16 * 16)
        for (const auto axis : {Qt::XAxis, Qt::YAxis, Qt::ZAxis})
            if (std::abs(directions[axis].z()) < .99999f && face(axis).containsPoint(offset, Qt::OddEvenFill))
                return Target{axis, true, directions[axis].z() < 0};
    return {};
}

QImage ViewAxes::image(qreal scale, std::optional<Target> hovered) const
{
    const int pixels = qRound(extent * scale);
    QImage image(pixels, pixels, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(scale);
    image.fill(Qt::transparent);
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(extent / 2., extent / 2.);
    const auto background = paper();
    const QColor colors[] = {rapidColor(), feedColor(), contourColor()};
    // Fade only the hub as a label approaches the origin. Do not shift
    // endpoints or change the projected direction when looking down an axis.
    qreal distance = axisLength;
    for (auto axis : depthOrder)
        distance = std::min(distance, QLineF({}, tip(axis)).length());
    p.setOpacity(std::clamp(distance / (cubeHalfSide + labelRadius), 0., 1.));
    for (int i = 0; i < 3; ++i)
    {
        const auto n = directions[i].z() < 0 ? -directions[i] : directions[i];
        if (n.z() < .001f)
            continue;
        const float light = QVector3D::dotProduct(n, {-.28f, .65f, .53f});
        const int gray = (dark() ? 77 : 170) + qRound(65 * light);
        p.setPen(QPen(background, .9, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        const bool active = hovered && hovered->face && hovered->axis == i;
        p.setBrush(active ? colors[i] : QColor(gray, gray + 2, gray + 5));
        p.drawPolygon(face(i));
    }
    p.setOpacity(1.);
    for (const auto i : depthOrder)
    {
        QLineF stem(QPointF(), tip(i));
        const auto length = stem.length();
        if (length <= labelRadius)
            continue;

        // A front axis emerges at its face centre. For a rear axis, follow
        // the sight line to the first side edge of the cube. Its projection
        // is the silhouette, continuous with the face centre at grazing angles.
        qreal start = cubeHalfSide;
        if (directions[i].z() < 0)
        {
            const auto side = std::max(std::abs(directions[(i + 1) % 3].z()),
                                       std::abs(directions[(i + 2) % 3].z()));
            if (side == 0)
                continue;
            start += cubeHalfSide * -directions[i].z() / side;
        }
        const auto end = 1. - labelRadius / length;
        if (start / axisLength >= end)
            continue;
        p.setPen(QPen(colors[i], 1.6, Qt::SolidLine, Qt::FlatCap));
        p.drawLine(stem.pointAt(start / axisLength), stem.pointAt(end));
    }

    auto font = p.font();
    font.setPixelSize(12);
    font.setWeight(QFont::DemiBold);
    for (const auto i : depthOrder)
    {
        const bool active = hovered && !hovered->face && hovered->axis == i;
        p.setBrush(active ? colors[i] : background);
        p.setPen(QPen(colors[i], active ? 2. : 1.35));
        const auto center = tip(i);
        p.drawEllipse(center, labelRadius, labelRadius);
        QPainterPath text;
        text.addText({}, font, QStringLiteral("XYZ").at(i));
        text.translate(center - text.boundingRect().center());
        if (!active)
            p.strokePath(text, QPen(background, 1.2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.fillPath(text, active ? background : colors[i]);
    }
    return image;
}

namespace
{
QQuaternion planeView(Qt::Axis normal, bool reverse)
{
    // Keep Z horizontal in both longitudinal views and X up when looking at an end.
    switch (normal)
    {
        case Qt::XAxis: return QQuaternion::fromAxisAndAngle(1, 0, 0, reverse ? -90 : 90);
        case Qt::YAxis: return QQuaternion::fromAxisAndAngle(1, 0, 0, reverse ? 180 : 0);
        case Qt::ZAxis: return QQuaternion::fromAxisAndAngle(0, 1, 0, reverse ? 90 : -90);
    }
    return {};
}

QQuaternion magneticView(const QQuaternion& freeView)
{
    // Match the nearest plane even if the user has rolled the model. Level the
    // in-plane axes only when they are already near a quarter turn.
    const auto eye = freeView.conjugated().rotatedVector({0, 0, 1});
    for (const auto axis : {Qt::XAxis, Qt::YAxis, Qt::ZAxis})
    {
        const auto view = planeView(axis, false);
        const auto normal = view.conjugated().rotatedVector({0, 0, 1});
        const auto cosine = QVector3D::dotProduct(eye, normal);
        if (std::abs(cosine) < std::cos(8.f * std::numbers::pi_v<float> / 180.f))
            continue;
        const auto aligned = planeView(axis, cosine < 0);
        const auto roll = (freeView * aligned.conjugated()).normalized();
        const auto angle = 2.f * std::atan2(roll.z(), roll.scalar()) * 180.f / std::numbers::pi_v<float>;
        const auto offset = std::remainder(angle, 90.f);
        return QQuaternion::fromAxisAndAngle(0, 0, 1, std::abs(offset) < 8.f ? angle - offset : angle) * aligned;
    }
    return freeView;
}
} // namespace

struct Part3D::AnalyticOutline
{
    struct Segment
    {
        compute::Point fromTangent, toTangent;
        float first, last; // fractions of one real feature, not of display facets
        bool circular;
    };
    ProfileOutline outline;
    QVector<Segment> segments;

    static std::unique_ptr<const AnalyticOutline> make(const compute::MeridianProfile& profile,
                                                       const TurningProfile* shaft = nullptr)
    {
        if (profile.capability() != compute::MeridianProfileCapability::CertifiedMonotoneSection ||
            (!shaft && profile.role() == compute::MeridianProfileRole::Aim) || profile.outer().empty())
            return {};
        auto result = std::make_unique<AnalyticOutline>();
        double span = profile.length();
        for (const auto& edge : profile.outer())
            span = std::max(span, 2 * compute::meridianBounds(edge.curve).maxR);
        if (!std::isfinite(span) || !(span > 0) || profile.outer().size() + profile.inner().size() > 128)
            return {};

        int edges = 0;
        // Keep the certified fillet smooth in the existing close-up Fit view.
        const double sagitta = span / 32768.;
        const auto append = [&](const compute::MeridianEdge& edge, bool reversed = false)
        {
            const auto curve = reversed ? compute::reverseMeridianCurve(edge.curve) : edge.curve;
            const auto* arc = std::get_if<compute::MeridianArc>(&curve);
            int steps = 1;
            if (arc)
            {
                const auto radius = std::hypot(arc->from.z - arc->center.z, arc->from.r - arc->center.r);
                const auto angle = 4 * std::asin(std::sqrt(std::clamp(sagitta / radius / 2., 0., 1.)));
                if (!(angle > 0))
                    return false;
                steps = int(std::clamp(std::ceil(std::abs(arc->signedSweepRadians) / angle), 4., 64.));
            }
            if ((edges += steps) > 256)
                return false;
            const auto tangent = [&](compute::Point point)
            {
                if (arc)
                    return compute::Point{-(point.r - arc->center.r) * arc->signedSweepRadians,
                                           (point.z - arc->center.z) * arc->signedSweepRadians};
                const auto& line = std::get<compute::MeridianLine>(curve);
                return compute::Point{line.to.z - line.from.z, line.to.r - line.from.r};
            };
            auto id = edge.role == compute::MeridianBoundaryRole::Axis ? QString{} : QString::fromStdString(edge.id);
            if (shaft)
            {
                const bool reverse = shaft->outer.first().shoulderRadius == 0;
                const auto small = shaft->outer[reverse ? 1 : 0].id;
                if (id == "cad.od.1") id = small;
                else if (id == "cad.od.2") id = shaft->outer[reverse ? 0 : 1].id;
                else if (id == "cad.fillet.1") id = small + "/shoulderRadius";
                else if (id == "cad.shoulder.1") id = small + "/shoulder";
                else if (edge.role == compute::MeridianBoundaryRole::FrontFace) id = "front";
                else if (edge.role == compute::MeridianBoundaryRole::BackFace) id = "back";
            }
            for (int i = 0; i < steps; ++i)
            {
                const auto first = double(i) / steps, last = double(i + 1) / steps;
                const auto from = compute::pointAt(curve, first), to = compute::pointAt(curve, last);
                result->outline.points.append(QPointF(from.z, from.r));
                result->outline.surfaces.append(id);
                result->segments.append({tangent(from), tangent(to), float(first), float(last), arc != nullptr});
            }
            return true;
        };
        if (const auto& face = profile.frontFace(); face && !append(*face))
            return {};
        for (const auto& edge : profile.outer())
            if (!append(edge))
                return {};
        if (const auto& face = profile.backFace(); face && !append(*face))
            return {};
        for (auto edge = profile.inner().rbegin(); edge != profile.inner().rend(); ++edge)
            if (!append(*edge, true))
                return {};
        if (const auto& closure = profile.axis(); closure && !append(*closure, true))
            return {};
        result->blendTangencies();
        return result;
    }

    static std::unique_ptr<const AnalyticOutline> fromOutline(ProfileOutline outline)
    {
        auto result = std::make_unique<AnalyticOutline>();
        const auto& points = outline.points;
        auto arc = outline.arcs.begin();
        for (qsizetype i = 0; i < points.size(); ++i)
        {
            const auto a = points[i], b = points[(i + 1) % points.size()];
            const auto index = static_cast<std::size_t>(i);
            if (arc == outline.arcs.end() || index < arc->first)
            {
                const compute::Point t{b.x() - a.x(), b.y() - a.y()};
                result->segments.append({t, t, 0.f, 1.f, false});
                continue;
            }
            const QPointF c(arc->center.z, arc->center.r);
            const auto u = a - c, v = b - c;
            const auto direction = std::copysign(1., u.x() * v.y() - u.y() * v.x());
            const auto tangent = [direction](QPointF n)
            {
                return compute::Point{-direction * n.y(), direction * n.x()};
            };
            const auto n = index - arc->first;
            result->segments.append({tangent(u), tangent(v), float(n) / arc->count, float(n + 1) / arc->count, true});
            if (n + 1 == arc->count)
                ++arc;
        }
        result->outline = std::move(outline);
        result->blendTangencies();
        return result;
    }

    void blendTangencies()
    {
        // The shader darkens t=0 and t=1 as physical rims. A tangent
        // fillet joint has no such rim. Move that endpoint to the interior
        // of the shading range for both complete features, not individual
        // tessellation segments. Keep hard corners and mesh positions.
        const auto tangentArcJoin = [](const Segment& before, const Segment& after)
        {
            if (!before.circular && !after.circular)
                return false;
            const auto a = before.toTangent, b = after.fromTangent;
            const auto scale = std::hypot(a.z, a.r) * std::hypot(b.z, b.r);
            return scale > 0. && a.z * b.z + a.r * b.r > 0. &&
                   std::abs(a.z * b.r - a.r * b.z) <= 1.e-8 * scale;
        };
        auto& features = segments;
        for (qsizetype first = 0; first < features.size();)
        {
            auto last = first;
            while (last + 1 < features.size() && features[last].last < 1.f)
                ++last;
            const auto low = first > 0 && tangentArcJoin(features[first - 1], features[first]) ? .5f : 0.f;
            const auto high = last + 1 < features.size() && tangentArcJoin(features[last], features[last + 1]) ? .5f : 1.f;
            for (auto i = first; i <= last; ++i)
            {
                features[i].first = std::lerp(low, high, features[i].first);
                features[i].last = std::lerp(low, high, features[i].last);
            }
            first = last + 1;
        }
    }
};

Part3D::Part3D(QWidget* parent, WheelZoom mode) : QOpenGLWidget(parent), wheelZoom(mode)
{
    // The projected tool paths share the mesh framebuffer. Painter antialiasing
    // needs multisampling there too. Qt falls back when the driver has no MSAA.
    auto surface = format();
    surface.setSamples(4);
    setFormat(surface);
    setObjectName("part3D");
    setMinimumHeight(280);
    setFocusPolicy(Qt::StrongFocus);
    setMouseTracking(true);
    nextInteractiveFrame.setSingleShot(true);
    nextInteractiveFrame.setTimerType(Qt::PreciseTimer);
    connect(&nextInteractiveFrame, &QTimer::timeout, this, &Part3D::updateInteractiveView);
    resetView();
}
Part3D::~Part3D()
{
    if (context())
    {
        makeCurrent();
        buffer.destroy();
        shader.removeAllShaders();
        doneCurrent();
    }
}
void Part3D::setParameters(const Parameters& p)
{
    const bool replacingAnalytic = bool(analyticOutline);
    clearAnalyticMachiningSetup();
    if (parameters == p && !replacingAnalytic)
        return;
    if (!replacingAnalytic && hasProfile(parameters) && hasProfile(p))
    {
        const auto before = parameters.json().value("turning").toObject();
        const auto after = p.json().value("turning").toObject();
        if (!highlightedSurfaces.contains("drill/tip") &&
            before.value("outer") == after.value("outer") && before.value("inner") == after.value("inner") &&
            before.value("firstEndLeft").toBool() == after.value("firstEndLeft").toBool())
        {
            parameters = p;
            return;
        }
    }
    else if (!replacingAnalytic && !hasProfile(parameters) && !hasProfile(p))
    {
        const auto& sizes = dimensions();
        if (std::all_of(sizes.cbegin(), sizes.cend(), [&](const Dimension& size)
                        { return parameters.n(size.nominal) == p.n(size.nominal); }))
            return;
    }
    if (!drawablePart(p))
        return;
    parameters = p;
    dirty = true;
    update();
}
void Part3D::setMachiningSetup(const Parameters& p, bool flipped, const QRectF& travel)
{
    clearAnalyticMachiningSetup();
    checkSetupVisibility = true;
    if (parameters == p && setupFlipped == flipped && machiningTravel == travel)
    {
        update();
        return;
    }
    parameters = p;
    setupFlipped = flipped;
    machiningTravel = travel;
    dirty = true;
    update();
}

bool Part3D::setAnalyticMachiningSetup(std::shared_ptr<const compute::MeridianProfile> source, const QRectF& travel,
                                     bool flipped)
{
    if (!source || travel.isEmpty())
        return false;
    auto outline = AnalyticOutline::make(*source);
    if (!outline)
        return false;
    // Reflect only the CAD mesh for the rear setup; decoded moves already
    // use its working datum and go through the ordinary setup projection.
    analyticOutline = std::move(outline);
    analyticFitAfterRebuild.reset();
    machiningTravel = travel;
    setupFlipped = flipped;
    checkSetupVisibility = true;
    highlightedSurfaces.clear();
    previewStock.reset();
    dirty = true;
    update();
    return true;
}

void Part3D::clearAnalyticMachiningSetup()
{
    if (!analyticOutline)
        return;
    analyticOutline.reset();
    analyticFitAfterRebuild.reset();
    machiningTravel.reset();
    dirty = true;
    meshCount = 0;
    pickMesh.clear();
    update();
}

QTransform Part3D::setupProjection() const
{
    // The setup flip has already been applied to the mesh. Applying it to
    // the parsed NC moves again would mirror the second setup twice.
    const auto m = viewProjection();
    const auto toPixel = [&](QVector3D v)
    {
        const auto p = m.map(v);
        return QPointF((1. + p.x()) * width() / 2., (1. - p.y()) * height() / 2.);
    };
    const auto center = toPixel({});
    const auto z = (toPixel({1, 0, 0}) - center) * modelScale;
    const auto x = (toPixel({0, 1, 0}) - center) * modelScale;
    const auto origin = center + z * centerDistance;
    return {z.x(), z.y(), x.x(), x.y(), origin.x(), origin.y()};
}

void Part3D::setHighlightedSurfaces(const QStringList& surfaces, const std::optional<Calculations>& drillPreview)
{
    if (highlightedSurfaces != surfaces || previewStock || drillPreview)
    {
        dirty |= previewStock.has_value() || drillPreview.has_value();
        previewStock = drillPreview;
        dirty |= highlightedSurfaces.contains("drill/tip") != surfaces.contains("drill/tip");
        highlightedSurfaces = surfaces;
        update();
    }
}
void Part3D::setSetupFlipped(bool flipped)
{
    if (!analyticOutline && setupFlipped != flipped)
    {
        setupFlipped = flipped;
        dirty = true;
        update();
    }
}
void Part3D::setSection(bool value)
{
    if (section == value)
        return;
    section = value;
    dirty = true;
    update();
}
void Part3D::setSurfacePicking(bool enabled, bool wholeLand)
{
    pickingLand = wholeLand;
    if (pickingSurface == enabled)
        return;
    pickingSurface = enabled;
    if (enabled)
        dirty = true;
    else
        pickMesh = {};
    update();
}
void Part3D::resetView()
{
    alignment.reset();
    hoverAxis({});
    fitView();
    setRotation(planeView(Qt::YAxis, false));
}
void Part3D::fitView()
{
    analyticFitAfterRebuild.reset();
    rotationCenter = {};
    pan = {};
    zoom = 1;
    update();
}
void Part3D::zoomToSetupArea(const QRectF& area)
{
    if (!machiningTravel || area.isEmpty())
        return;
    if (dirty)
    {
        // A Fit click right after 3D is shown must use the first new projection,
        // not be lost or apply the scale of the previous part.
        if (analyticOutline)
        {
            analyticFitAfterRebuild = area;
            update();
        }
        return;
    }
    if (analyticOutline)
        checkSetupVisibility = false;
    const auto box = setupProjection().mapRect(area);
    const auto c = area.center();
    pan = {};
    rotationCenter = QVector3D(float(c.x() + centerDistance), float(c.y()), 0) * modelScale;
    const double factor = std::min(.80 * width() / std::max(1., box.width()),
                                   .76 * height() / std::max(1., box.height()));
    zoom = std::clamp(float(zoom * factor), .4f, 20.f);
    update();
}
void Part3D::setRotation(const QQuaternion& rotation)
{
    orientation = rotation.normalized();
    axes.turn(orientation);
    updateInteractiveView();
}
QString Part3D::planeName(Qt::Axis normal)
{
    return normal == Qt::XAxis ? "YZ" : normal == Qt::YAxis ? "XZ" : "XY";
}
void Part3D::alignToPlane(Qt::Axis normal, bool reverse)
{
    animateTo(planeView(normal, reverse));
}

void Part3D::animateTo(const QQuaternion& target)
{
    alignment.reset();
    const float dot = std::min(1.f, std::abs(QQuaternion::dotProduct(orientation, target)));
    if (target == orientation || dot >= 1.f || !isVisible())
    {
        setRotation(target);
        return;
    }
    hoverAxis({});
    const auto angle = 2.f * std::acos(dot) / std::numbers::pi_v<float>;
    alignment = Alignment{orientation, target, Clock::now(), .075f + .145f * angle};
    update();
}

void Part3D::advanceAlignment()
{
    // Advance only on a drawn frame. A delayed repaint or a second click
    // must not take the camera directly to the end of the previous turn.
    auto& turn = *alignment;
    const auto now = Clock::now();
    turn.elapsed += std::min(.024f, std::chrono::duration<float>(now - turn.lastFrame).count());
    turn.lastFrame = now;
    if (turn.elapsed >= turn.duration)
    {
        orientation = turn.to;
        axes.turn(orientation);
        alignment.reset();
        if (underMouse())
            hoverAxis(axisAt(mapFromGlobal(QCursor::pos())));
        return;
    }
    const auto t = .5f - .5f * std::cos(std::numbers::pi_v<float> * turn.elapsed / turn.duration);
    setRotation(QQuaternion::slerp(turn.from, turn.to, t));
}

void Part3D::initializeGL()
{
    initializeOpenGLFunctions();
    const char* vertex = R"(
        attribute vec3 position; attribute vec3 normal;
        attribute float along;
        uniform mat4 mvp; uniform mat3 normalMatrix;
        varying vec3 n;
        varying float depth, t;
        void main(){
            n = normalize(normalMatrix * normal);
            depth = (normalMatrix * position).z;
            t = along;
            gl_Position = mvp * vec4(position, 1.0);
        }
    )";
    const char* fragment = R"(
        varying vec3 n;
        varying float depth, t;
        uniform vec3 color;
        void main(){
            float light = 0.38 + 0.62 * abs(dot(normalize(n), normalize(vec3(-0.3, 0.6, 1.0))));
            #ifndef GL_ES
            // Only the two circles bounding a surface, never the tessellation seams.
            float edge = min(t, 1.0 - t) / max(fwidth(t), 0.00001);
            light *= mix(0.52, 1.0, smoothstep(0.0, 1.25, edge));
            #endif
            // Facing the end, successive shoulders have identical normals but different depths.
            gl_FragColor = vec4(color * light * (0.90 + 0.18 * depth), 1.0);
        }
    )";
    if (!shader.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) ||
        !shader.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment))
        return;
    shader.bindAttributeLocation("position", 0);
    shader.bindAttributeLocation("normal", 1);
    shader.bindAttributeLocation("along", 2);
    if (!shader.link() || !buffer.create())
        return;
    ready = true;
}
void Part3D::rebuild()
{
    meshCount = 0;
    pickMesh.clear();
    surfaceVertices.clear();
    endRims.clear();
    ProfileOutline legacy;
    std::unique_ptr<const AnalyticOutline> shaft;
    if (!analyticOutline)
    {
        const auto turning = hasProfile(parameters) ? profileOf(parameters) : TurningProfile{};
        if (turning.hasShoulderFillet() && !turning.hasBoreArc())
        {
            auto exact = compute::filletedShaftMeridian(geometry_detail::axialProfile(turning), machiningTravel.has_value());
            if (exact && turning.outer.first().shoulderRadius == 0)
                exact = compute::mirrorMeridianProfile(*exact).profile;
            if (exact)
                shaft = AnalyticOutline::make(*exact, &turning);
        }
        if (!shaft)
            legacy = turning.outer.isEmpty() ? sleeveOutline(parameters, machiningTravel.has_value()) :
                 highlightedSurfaces.contains("drill/tip")
                     ? drilledStock(parameters, previewStock ? *previewStock : profileCalculations(parameters, turning)) :
                 profileOutline(turning, machiningTravel.has_value());
        if (!legacy.arcs.empty())
            shaft = AnalyticOutline::fromOutline(std::move(legacy));
    }
    const auto* curved = shaft ? shaft.get() : analyticOutline.get();
    const auto& outline = curved ? curved->outline : legacy;
    const auto& profile = outline.points;
    double length = 0, diameter = 0;
    for (const auto& pt : profile)
    {
        length = std::max(length, -pt.x());
        diameter = std::max(diameter, 2 * pt.y());
    }
    if (length <= 0 || diameter <= 0)
        return;
    const auto axialSign = setupFlipped ? -1.f : 1.f;
    centerDistance = length / 2;
    double spanMm = std::max(length, diameter);
    if (machiningTravel)
    {
        const auto& range = *machiningTravel;
        spanMm = std::max({spanMm, 2 * std::abs(range.left() + centerDistance),
                           2 * std::abs(range.right() + centerDistance), 2 * std::abs(range.top()),
                           2 * std::abs(range.bottom())});
    }
    modelScale = static_cast<float>(1.8 / spanMm);
    const auto point = [&](const QPointF& p, const QPointF& ring)
    {
        return QVector3D(axialSign * static_cast<float>(p.x() + centerDistance) * modelScale,
                         static_cast<float>(p.y() * ring.x()) * modelScale,
                         static_cast<float>(p.y() * ring.y()) * modelScale);
    };
    const int count = section ? 96 : 128;
    QVector<Vertex> vertices;
    vertices.reserve(6 * count * profile.size());
    // Leave the upper front quadrant open in the initial XZ view.
    const double start = section ? std::numbers::pi / 2 : 0;
    const double span = section ? std::numbers::pi * 1.5 : std::numbers::pi * 2;
    QVector<QPointF> ring(count + 1);
    for (int step = 0; step <= count; ++step)
    {
        const double angle = start + span * step / count;
        ring[step] = {std::cos(angle), std::sin(angle)};
    }
    for (qsizetype i = 0; i < profile.size(); ++i)
    {
        const auto a = profile[i], b = profile[(i + 1) % profile.size()];
        const auto& id = outline.surfaces[i];
        if (curved)
        {
            // The virtual axis closes the cut plane, not a revolved surface.
            if (a.y() == 0 && b.y() == 0)
                continue;
            const auto firstVertex = int(vertices.size());
            const auto& curve = curved->segments[i];
            const auto normal = [&](compute::Point t, QPointF radial)
            {
                return QVector3D(axialSign * float(-t.r), float(t.z * radial.x()), float(t.z * radial.y()));
            };
            for (int step = 0; step < count; ++step)
            {
                const auto u = ring[step], v = ring[step + 1];
                const auto ta = a.y() > 0 ? curve.first : .5f, tb = b.y() > 0 ? curve.last : .5f;
                const Vertex a0{point(a, u), normal(curve.fromTangent, u), ta};
                const Vertex a1{point(a, v), normal(curve.fromTangent, v), ta};
                const Vertex b0{point(b, u), normal(curve.toTangent, u), tb};
                const Vertex b1{point(b, v), normal(curve.toTangent, v), tb};
                if (b.y() > 0)
                    vertices << a0 << b0 << b1;
                if (a.y() > 0)
                    vertices << a0 << b1 << a1;
            }
            if (!id.isEmpty())
            {
                const auto range = std::pair{firstVertex, int(vertices.size()) - firstVertex};
                surfaceVertices.insert(id, range);
            }
            if (id == "front" || id == "back")
            {
                auto& rim = endRims[id];
                for (const auto& sample : ring)
                    rim.append(point(a.y() > b.y() ? a : b, sample));
            }
            continue;
        }
        if (!id.isEmpty())
            surfaceVertices.insert(id, {int(vertices.size()), 6 * count});
        if (id == "front" || id == "back")
        {
            auto& rim = endRims[id];
            const auto outside = a.y() > b.y() ? a : b;
            for (const auto& sample : ring)
                rim.append(point(outside, sample));
        }
        // Interpolate around the revolution, keeping a hard edge at every profile break.
        const auto normal = [&](QPointF radial)
        {
            const auto dz = axialSign * (b.x() - a.x());
            return QVector3D(float(a.y() - b.y()), float(dz * radial.x()), float(dz * radial.y()));
        };
        for (int step = 0; step < count; ++step)
        {
            const auto u = ring[step], v = ring[step + 1];
            // A ring of radius zero is a point on the axis, not a visible circular edge.
            const Vertex a0{point(a, u), normal(u), a.y() > 0 ? 0.f : .5f};
            const Vertex b0{point(b, u), a0.normal, b.y() > 0 ? 1.f : .5f};
            const Vertex a1{point(a, v), normal(v), a0.along}, b1{point(b, v), a1.normal, b0.along};
            vertices << a0 << b0 << b1 << a0 << b1 << a1;
        }
    }
    if (section)
    {
        const auto triangle = [&](QVector3D a, QVector3D b, QVector3D c, QVector3D normal)
        {
            vertices.append({a, normal});
            vertices.append({b, normal});
            vertices.append({c, normal});
        };
        // Keep equal-diameter lands distinct in the revolved surface mesh.
        // Their shared station is duplicated in the outline, but an identical
        // candidate vertex would block an ear of the section cap.
        const auto samePoint = [&](int lhs, int rhs)
        {
            return profile[lhs].x() == profile[rhs].x() && profile[lhs].y() == profile[rhs].y();
        };
        QVector<int> indices;
        indices.reserve(profile.size());
        for (int i = 0; i < profile.size(); ++i)
            if (indices.isEmpty() || !samePoint(indices.last(), i))
                indices.append(i);
        if (indices.size() > 1 && samePoint(indices.first(), indices.last()))
            indices.removeLast();
        const auto cross = [](const QPointF& a, const QPointF& b, const QPointF& c)
        { return (b.x() - a.x()) * (c.y() - a.y()) - (b.y() - a.y()) * (c.x() - a.x()); };
        double area = 0;
        for (qsizetype i = 0; i < profile.size(); ++i)
        {
            const auto& a = profile[i];
            const auto& b = profile[(i + 1) % profile.size()];
            area += a.x() * b.y() - b.x() * a.y();
        }
        const double direction = area > 0 ? 1 : -1;
        while (indices.size() >= 3)
        {
            bool found = false;
            for (qsizetype i = 0; i < indices.size(); ++i)
            {
                const int ia = indices[(i + indices.size() - 1) % indices.size()], ib = indices[i],
                          ic = indices[(i + 1) % indices.size()];
                const auto a = profile[ia], b = profile[ib], c = profile[ic];
                if (cross(a, b, c) * direction <= 1e-9)
                    continue;
                bool contains = false;
                for (auto candidate : indices)
                    if (candidate != ia && candidate != ib && candidate != ic)
                    {
                        const auto q = profile[candidate];
                        if (cross(a, b, q) * direction >= -1e-9 && cross(b, c, q) * direction >= -1e-9 &&
                            cross(c, a, q) * direction >= -1e-9)
                        {
                            contains = true;
                            break;
                        }
                    }
                if (contains)
                    continue;
                const auto& first = ring.first();
                const auto& last = ring.last();
                triangle(point(a, first), point(b, first), point(c, first),
                         {0, static_cast<float>(first.y()), static_cast<float>(-first.x())});
                triangle(point(a, last), point(b, last), point(c, last),
                         {0, static_cast<float>(-last.y()), static_cast<float>(last.x())});
                indices.removeAt(i);
                found = true;
                break;
            }
            if (!found)
                break;
        }
    }
    meshCount = int(vertices.size());
    buffer.bind();
    buffer.allocate(vertices.constData(), static_cast<int>(vertices.size() * sizeof(Vertex)));
    buffer.release();
    if (pickingSurface || machiningTravel)
        pickMesh = std::move(vertices);
    dirty = false;
}
QMatrix4x4 Part3D::viewProjection() const
{
    QMatrix4x4 matrix;
    const float aspect = float(std::max(1, width())) / std::max(1, height());
    const float distance = 3.6f / std::min(1.f, aspect);
    // Keep a single parallel projection through every intermediate frame of a turn.
    const float h = viewHalfSpan / std::min(1.f, aspect);
    // Pan in the camera plane before projection. The same transform drives
    // the mesh, NC overlay and inverse picking ray. Axes remain in the corner.
    matrix.ortho(-aspect * h, aspect * h, -h, h, .1f, 100.f);
    matrix.translate(float(pan.x()), float(-pan.y()), 0.f);
    matrix.scale(zoom, zoom, 1);
    matrix.translate(0, 0, -distance);
    matrix.rotate(orientation);
    matrix.translate(-rotationCenter);
    return matrix;
}
QString Part3D::surfaceAt(QPointF position) const
{
    if (!pickingSurface || dirty || pickMesh.isEmpty() || width() <= 0 || height() <= 0)
        return {};
    const float x = float(2 * position.x() / width() - 1);
    const float y = float(1 - 2 * position.y() / height());
    const auto inverse = viewProjection().inverted();
    const auto origin = inverse.map(QVector3D(x, y, -1));
    const auto direction = (inverse.map(QVector3D(x, y, 1)) - origin).normalized();
    double nearest = std::numeric_limits<double>::infinity();
    int hit = -1;
    // Intersect the actual displayed mesh, including unselectable shoulders and section caps.
    // The nearest triangle occludes any selectable cylinder behind it.
    for (int i = 0; i + 2 < pickMesh.size(); i += 3)
    {
        const auto& a = pickMesh[i].position;
        const auto ab = pickMesh[i + 1].position - a, ac = pickMesh[i + 2].position - a;
        const auto normal = QVector3D::crossProduct(direction, ac);
        const double determinant = QVector3D::dotProduct(ab, normal);
        if (std::abs(determinant) < 1.e-12)
            continue;
        const auto offset = origin - a;
        const double u = QVector3D::dotProduct(offset, normal) / determinant;
        if (u < 0 || u > 1)
            continue;
        const auto cross = QVector3D::crossProduct(offset, ab);
        const double v = QVector3D::dotProduct(direction, cross) / determinant;
        const double depth = QVector3D::dotProduct(ac, cross) / determinant;
        if (v >= 0 && u + v <= 1 && depth >= 0 && depth < nearest)
        {
            nearest = depth;
            hit = i;
        }
    }
    for (auto it = surfaceVertices.cbegin(); it != surfaceVertices.cend(); ++it)
        if (hit >= it->first && hit < it->first + it->second)
        {
            if (pickingLand)
                return ProfileOutline::owner(it.key());
            return it.key().endsWith("/shoulder") ? QString{} : it.key();
        }
    return {};
}
bool Part3D::setupInView() const
{
    // Test the projected triangles, including a rotated part or an end view
    // through a bore. The origin and the toolpath alone are insufficient.
    const auto matrix = viewProjection();
    const QRectF screen(-1., -1., 2., 2.);
    for (int i = 0; i + 2 < pickMesh.size(); i += 3)
    {
        const auto a = matrix.map(pickMesh[i].position).toPointF();
        const auto b = matrix.map(pickMesh[i + 1].position).toPointF();
        const auto c = matrix.map(pickMesh[i + 2].position).toPointF();
        if (screen.contains(a) || screen.contains(b) || screen.contains(c))
            return true;
        if (std::min({a.x(), b.x(), c.x()}) > 1 || std::max({a.x(), b.x(), c.x()}) < -1 ||
            std::min({a.y(), b.y(), c.y()}) > 1 || std::max({a.y(), b.y(), c.y()}) < -1)
            continue;
        QPainterPath triangle(a);
        triangle.lineTo(b);
        triangle.lineTo(c);
        triangle.closeSubpath();
        if (triangle.intersects(screen))
            return true;
    }
    return false;
}

void Part3D::paintGL()
{
    // Keep the overlay in the same framebuffer even when a parent widget is being captured.
    QOpenGLPaintDevice target(size() * devicePixelRatioF());
    target.setDevicePixelRatio(devicePixelRatioF());
    QPainter p(&target);
    p.beginNativePainting();
    glEnable(GL_DEPTH_TEST);
    const auto background = paper();
    glClearColor(background.redF(), background.greenF(), background.blueF(), 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (!ready)
    {
        p.endNativePainting();
        p.setPen(muted());
        p.drawText(rect(), Qt::AlignCenter, "3D-просмотр недоступен");
        return;
    }
    if (dirty)
        rebuild();
    if (alignment)
        advanceAlignment();
    if (analyticFitAfterRebuild && !dirty)
        zoomToSetupArea(*std::exchange(analyticFitAfterRebuild, std::nullopt));
    if (checkSetupVisibility && machiningTravel && !dirty)
    {
        checkSetupVisibility = false;
        if ((!pan.isNull() || !rotationCenter.isNull() || zoom != 1) && !setupInView())
            fitView();
    }
    QMatrix4x4 model;
    model.rotate(orientation);
    shader.bind();
    shader.setUniformValue("mvp", viewProjection());
    shader.setUniformValue("normalMatrix", model.normalMatrix());
    const auto baseColor = dark() ? QVector3D(.78f, .78f, .78f) : QVector3D(.72f, .72f, .72f);
    shader.setUniformValue("color", baseColor);
    buffer.bind();
    shader.enableAttributeArray(0);
    shader.enableAttributeArray(1);
    shader.setAttributeBuffer(0, GL_FLOAT, 0, 3, sizeof(Vertex));
    shader.setAttributeBuffer(1, GL_FLOAT, sizeof(QVector3D), 3, sizeof(Vertex));
    shader.enableAttributeArray(2);
    shader.setAttributeBuffer(2, GL_FLOAT, offsetof(Vertex, along), 1, sizeof(Vertex));
    glDrawArrays(GL_TRIANGLES, 0, meshCount);
    if (!highlightedSurfaces.isEmpty())
    {
        const auto accent = accentColor();
        shader.setUniformValue("color", QVector3D(accent.redF(), accent.greenF(), accent.blueF()));
        glDepthFunc(GL_EQUAL);
        const auto highlight = [&](const QString& id)
        {
            const auto [first, last] = surfaceVertices.equal_range(id);
            for (auto it = first; it != last; ++it)
                glDrawArrays(GL_TRIANGLES, it->first, it->second);
        };
        for (const auto& id : highlightedSurfaces)
        {
            highlight(id);
            if (!id.contains('/'))
            {
                for (const auto* suffix : {"/shoulderRadius", "/boreArc"})
                    if (!highlightedSurfaces.contains(id + suffix))
                        highlight(id + suffix);
            }
        }
        glDepthFunc(GL_LESS);
    }
    shader.disableAttributeArray(0);
    shader.disableAttributeArray(1);
    shader.disableAttributeArray(2);
    buffer.release();
    shader.release();
    // The projected NC overlay is also the pick map. Never let a stale depth
    // test make a bore stroke invisible but still clickable through the face.
    glDisable(GL_DEPTH_TEST);
    p.endNativePainting();
    // At an exact side view the selected end faces have zero projected area.
    // Show their selected rims in the dimension and tool previews.
    if (!highlightedSurfaces.isEmpty() && std::abs(orientation.rotatedVector({1, 0, 0}).z()) < 1.e-5f)
    {
        const auto matrix = viewProjection();
        p.setPen(QPen(accentColor(), 2.));
        p.setRenderHint(QPainter::Antialiasing);
        for (const auto& id : highlightedSurfaces)
        {
            const auto rim = endRims.constFind(id);
            if (rim == endRims.cend())
                continue;
            QPolygonF edge;
            for (const auto& point : *rim)
            {
                const auto v = matrix.map(point);
                edge << QPointF((1. + v.x()) * width() / 2., (1. - v.y()) * height() / 2.);
            }
            p.drawPolyline(edge);
        }
    }
    if (machiningTravel)
        Q_EMIT drawMachiningOverlay(p, setupProjection());
    const auto overlay = axisImage();
    p.drawImage(QPointF(0, (target.height() - overlay.height()) / devicePixelRatioF()), overlay);
}
void Part3D::resizeGL(int width, int height)
{
    glViewport(0, 0, width, height);
}
void Part3D::updateInteractiveView()
{
    if (QSurfaceFormat::defaultFormat().swapInterval() != 0)
    {
        update();
        return;
    }
    if (nextInteractiveFrame.isActive())
        return;
    const double hz = screen() && screen()->refreshRate() > 1 ? screen()->refreshRate() : 60.;
    const auto interval = std::chrono::nanoseconds(qRound64(1.e9 / hz));
    const auto now = std::chrono::steady_clock::now();
    if (now < interactiveDeadline)
    {
        nextInteractiveFrame.start(std::chrono::ceil<std::chrono::milliseconds>(interactiveDeadline - now));
        return;
    }
    // Keep the display cadence across timer jitter; after an idle interval draw immediately.
    if (now - interactiveDeadline >= interval)
        interactiveDeadline = now;
    interactiveDeadline += interval;
    update();
}
std::optional<ViewAxes::Target> Part3D::axisAt(QPointF position) const
{
    if (position.x() > ViewAxes::extent || position.y() < height() - ViewAxes::extent || !ready)
        return {};
    return axes.hit(position - QPointF(ViewAxes::extent / 2., height() - ViewAxes::extent / 2.));
}
void Part3D::hoverAxis(std::optional<ViewAxes::Target> axis)
{
    if (axis == hoveredAxis)
        return;
    hoveredAxis = axis;
    if (axis)
    {
        setCursor(Qt::PointingHandCursor);
        const auto label = axis->reverse ? tr("Плоскость %1 с обратной стороны") : tr("Плоскость %1");
        setToolTip(label.arg(planeName(axis->axis)));
    }
    else
    {
        unsetCursor();
        setToolTip({});
    }
    update();
}
void Part3D::leaveEvent(QEvent* e)
{
    hoverAxis({});
    QOpenGLWidget::leaveEvent(e);
}
void Part3D::finishPan()
{
    panStart.reset();
    unsetCursor();
}

bool Part3D::event(QEvent* e)
{
    if (e->type() == QEvent::Show && machiningTravel)
        checkSetupVisibility = true;
    if (panStart && (e->type() == QEvent::UngrabMouse || e->type() == QEvent::WindowDeactivate ||
                     e->type() == QEvent::Hide))
        finishPan();
    return QOpenGLWidget::event(e);
}

void Part3D::mouseDoubleClickEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton)
    {
        finishPan();
        fitView();
        e->accept();
        return;
    }
    if (e->button() == Qt::LeftButton)
        mousePressEvent(e);
    else
        QOpenGLWidget::mouseDoubleClickEvent(e);
}

void Part3D::mousePressEvent(QMouseEvent* e)
{
    if (e->button() == Qt::MiddleButton)
    {
        alignment.reset();
        hoverAxis({});
        pressedAxis.reset();
        panStart = e->position();
        setCursor(Qt::ClosedHandCursor);
        e->accept();
        return;
    }
    if (panStart)
        return;
    if (e->button() != Qt::LeftButton)
    {
        QOpenGLWidget::mousePressEvent(e);
        return;
    }
    alignment.reset();
    pressMouse = e->position();
    pressedAxis = axisAt(pressMouse);
    pressOrientation = orientation;
    rotated = false;
}
void Part3D::mouseMoveEvent(QMouseEvent* e)
{
    if (panStart)
    {
        if (!e->buttons().testFlag(Qt::MiddleButton))
            finishPan();
        else
        {
            pan += (e->position() - *panStart) * viewUnitsPerPixel(size());
            panStart = e->position();
            updateInteractiveView();
        }
        return;
    }
    if (e->buttons().testFlag(Qt::LeftButton))
    {
        if (!rotated && (e->position() - pressMouse).manhattanLength() <= 4)
            return;
        hoverAxis({});
        rotated = true;
        const auto pivot = QRectF(rect()).center() + pan / viewUnitsPerPixel(size());
        const auto start = pressedAxis ? QPointF() : pressMouse - pivot;
        setRotation(orbit(start, e->position() - pressMouse, size()) * pressOrientation);
    }
    else if (!alignment)
        hoverAxis(axisAt(e->position()));
}
void Part3D::mouseReleaseEvent(QMouseEvent* e)
{
    if (panStart)
    {
        if (e->button() == Qt::MiddleButton)
        {
            pan += (e->position() - *panStart) * viewUnitsPerPixel(size());
            finishPan();
            hoverAxis(axisAt(e->position()));
            update();
        }
        e->accept();
        return;
    }
    if (e->button() == Qt::MiddleButton)
    {
        e->accept();
        return;
    }
    if (e->button() == Qt::LeftButton && !rotated && (e->position() - pressMouse).manhattanLength() <= 4)
    {
        const auto released = axisAt(e->position());
        if (pressedAxis && released == pressedAxis)
            alignToPlane(pressedAxis->axis, pressedAxis->reverse);
        else if (!pressedAxis && !released)
        {
            if (pickingSurface)
            {
                const auto id = surfaceAt(e->position());
                if (!id.isEmpty())
                    Q_EMIT surfacePicked(id, e->modifiers());
                else
                    Q_EMIT backgroundClicked();
            }
            else if (machiningTravel)
                Q_EMIT viewClicked(e->position(), e->modifiers());
            else
                Q_EMIT backgroundClicked();
        }
    }
    else if (e->button() == Qt::LeftButton && rotated && snapEnabled)
        animateTo(magneticView(orientation));
    QOpenGLWidget::mouseReleaseEvent(e);
}
void Part3D::wheelEvent(QWheelEvent* e)
{
    const auto steps = float(wheelZoomSteps(*e, wheelZoom));
    if (steps == 0)
    {
        e->ignore();
        return;
    }
    const auto next = std::clamp(zoom * std::pow(1.12f, steps), .4f, 20.f);
    const auto anchor = (e->position() - QRectF(rect()).center()) * viewUnitsPerPixel(size());
    pan += (anchor - pan) * (1. - next / zoom);
    zoom = next;
    e->accept();
    updateInteractiveView();
}
} // namespace pf::ui
