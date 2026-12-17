#include "analytic_step_view.h"
#include "compute/meridian_fillet_edit.h"
#include "core/model.h"
#include "drawing.h"
#include "theme.h"
#include <QButtonGroup>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QOpenGLBuffer>
#include <QOpenGLFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QPainter>
#include <QPainterPath>
#include <QQuaternion>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <numbers>

namespace pf::ui
{
namespace
{
using compute::MeridianArc;
using compute::MeridianCurve;
using compute::MeridianProfile;
using compute::Point;

struct VisualEdge
{
    MeridianCurve curve;
    bool axis = false;
};
struct DisplayModel
{
    double length = 0, maxRadius = 0;
    std::vector<VisualEdge> boundary;
};

std::shared_ptr<const DisplayModel> displayModel(const MeridianProfile& profile)
{
    if (profile.capability() != compute::MeridianProfileCapability::CertifiedMonotoneSection ||
        profile.role() == compute::MeridianProfileRole::Aim || profile.outer().empty())
        return {};
    auto result = std::make_shared<DisplayModel>();
    result->length = profile.length();
    const auto append = [&](const MeridianCurve& curve, bool axis = false)
    {
        result->maxRadius = std::max(result->maxRadius, compute::meridianBounds(curve).maxR);
        result->boundary.push_back({curve, axis});
    };
    if (const auto& face = profile.frontFace())
        append(face->curve);
    for (const auto& edge : profile.outer())
        append(edge.curve);
    if (const auto& face = profile.backFace())
        append(face->curve);
    for (auto edge = profile.inner().rbegin(); edge != profile.inner().rend(); ++edge)
        append(compute::reverseMeridianCurve(edge->curve));
    if (const auto& axis = profile.axis())
        append(compute::reverseMeridianCurve(axis->curve), true);
    if (!(result->length > 0) || !(result->maxRadius > 0) ||
        !std::isfinite(result->length) || !std::isfinite(result->maxRadius))
        return {};
    return result;
}

double arcRadius(const MeridianArc& arc)
{
    return std::hypot(arc.from.z - arc.center.z, arc.from.r - arc.center.r);
}

QPointF drawingPoint(Point pt)
{
    return {pt.z, -pt.r};
}

void appendPath(QPainterPath& path, const MeridianCurve& curve)
{
    if (const auto* arc = std::get_if<MeridianArc>(&curve))
    {
        constexpr auto degrees = 180. / std::numbers::pi;
        const auto c = drawingPoint(arc->center);
        const auto radius = arcRadius(*arc);
        const QRectF circle(c.x() - radius, c.y() - radius, 2 * radius, 2 * radius);
        const auto start = std::atan2(arc->from.r - arc->center.r, arc->from.z - arc->center.z) * degrees;
        // Qt expects mathematical angles even when the image Y axis points down.
        if (path.isEmpty())
            path.arcMoveTo(circle, start);
        path.arcTo(circle, start, arc->signedSweepRadians * degrees);
    }
    else
    {
        const auto& line = std::get<compute::MeridianLine>(curve);
        if (path.isEmpty())
            path.moveTo(drawingPoint(line.from));
        path.lineTo(drawingPoint(line.to));
    }
}

class SectionCanvas final : public QWidget
{
  public:
    explicit SectionCanvas(QWidget* parent) : QWidget(parent)
    {
        setObjectName("analyticStepSectionCanvas");
        setAccessibleName(tr("Точное сечение профиля STEP"));
        setMinimumSize(250, 216);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    void setModel(std::shared_ptr<const DisplayModel> value)
    {
        model = std::move(value);
        upper = {};
        contour = {};
        fillets = {};
        if (model)
        {
            for (const auto& edge : model->boundary)
            {
                appendPath(upper, edge.curve);
                if (edge.axis)
                    continue; // Only material closes along R=0; it is not a physical edge.
                QPainterPath segment;
                appendPath(segment, edge.curve);
                auto& strokes = std::holds_alternative<MeridianArc>(edge.curve) ? fillets : contour;
                strokes.addPath(segment);
            }
            upper.closeSubpath(); // The typed input is already a closed certified boundary.
        }
        update();
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.fillRect(rect(), paper());
        if (!model)
            return;
        p.setRenderHint(QPainter::Antialiasing);
        const auto plot = QRectF(rect()).adjusted(49, 18, -35, -30);
        const auto scale = std::min(plot.width() / model->length, (plot.height() / model->maxRadius) / 2);
        if (!(scale > 0) || !std::isfinite(scale))
            return;
        const double axisY = plot.center().y(), x0 = plot.center().x() + model->length * scale / 2;
        const double xL = plot.center().x() - model->length * scale / 2;
        const QTransform top(scale, 0, 0, scale, x0, axisY), bottom(scale, 0, 0, -scale, x0, axisY);

        QPainterPath material = top.map(upper);
        material.addPath(bottom.map(upper));
        auto neutral = muted();
        neutral.setAlpha(96);
        drawHatching(p, material, {x0, axisY}, std::clamp(scale * 1.8, 7., 13.), neutral);

        drawCenterLine(p, {xL - 14, axisY}, {x0 + 14, axisY}, scale);
        p.setPen(QPen(contourColor(), 1.55, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(top.map(contour));
        p.drawPath(bottom.map(contour));
        p.setPen(QPen(rapidColor(), 2.45, Qt::SolidLine, Qt::RoundCap));
        p.drawPath(top.map(fillets));
        p.drawPath(bottom.map(fillets));

        const double labelY = height() - 24.;
        const auto tick = [&](double x, const QString& value)
        {
            p.setPen(border());
            p.drawLine(QPointF(x, labelY - 5), QPointF(x, labelY));
            p.setPen(muted());
            p.drawText(QRectF(x - 22, labelY + 1, 44, 19), Qt::AlignHCenter | Qt::AlignTop, value);
        };
        p.setPen(border());
        p.drawLine(QPointF(xL, labelY - 5), QPointF(x0, labelY - 5));
        tick(xL, localized(-model->length));
        tick(x0, "0");
        p.setPen(muted());
        p.drawText(QRectF(x0 + 12, labelY - 4, 20, 17), Qt::AlignCenter, "Z");
        p.drawText(QRectF(8, axisY - model->maxRadius * scale - 8, 29, 17),
                   Qt::AlignRight | Qt::AlignVCenter, "R");
    }

  private:
    std::shared_ptr<const DisplayModel> model;
    QPainterPath upper, contour, fillets;
};

// Subdivision is only for the shaded picture. Fit spans the greater of
// length and diameter, and the chord sagitta target is that span / 4096.
// For the attested quarter torus and rings, the caps still meet the bound.
// Keep the guard even if later display profiles contain more complex arcs.
int samples(double turn, double radius, double sagitta, int minimum, int limit)
{
    if (!(radius > 0))
        return minimum;
    const auto step = 4 * std::asin(std::sqrt(std::clamp(sagitta / radius / 2, 0., 1.)));
    return step > 0 ? static_cast<int>(std::clamp(std::ceil(turn / step), double(minimum), double(limit))) : limit;
}

struct MeshVertex
{
    float point[3], normal[3], fillet;
};
struct SweepPoint
{
    Point position, derivative;
};

SweepPoint sweepPoint(const MeridianCurve& curve, double t)
{
    const auto position = compute::pointAt(curve, t);
    if (const auto* arc = std::get_if<MeridianArc>(&curve))
        return {position, {-(position.r - arc->center.r) * arc->signedSweepRadians,
                           (position.z - arc->center.z) * arc->signedSweepRadians}};
    const auto& line = std::get<compute::MeridianLine>(curve);
    return {position, {line.to.z - line.from.z, line.to.r - line.from.r}};
}

std::vector<MeshVertex> revolve(const DisplayModel& model)
{
    const auto span = std::max(model.length, 2 * model.maxRadius);
    if (!std::isfinite(span) || !(span > 0))
        return {};
    constexpr auto circle = 2 * std::numbers::pi;
    const auto error = span / 4096., scale = 1.72 / span;
    const int ringCount = samples(circle, model.maxRadius, error, 48, 128);
    std::vector<QPointF> ring;
    ring.reserve(static_cast<std::size_t>(ringCount + 1));
    for (int i = 0; i < ringCount; ++i)
    {
        const auto angle = circle * i / ringCount;
        ring.emplace_back(std::cos(angle), std::sin(angle));
    }
    ring.push_back(ring.front()); // Close the rendered seam exactly.
    const auto vertex = [&](SweepPoint s, QPointF direction, bool fillet)
    {
        const auto length = std::hypot(s.derivative.z, s.derivative.r);
        const auto nx = s.derivative.r / length, nr = -s.derivative.z / length;
        return MeshVertex{{float((s.position.z + model.length / 2) * scale),
                           float(s.position.r * scale * direction.x()), float(s.position.r * scale * direction.y())},
                          {float(nx), float(nr * direction.x()), float(nr * direction.y())}, fillet ? 1.f : 0.f};
    };
    std::vector<MeshVertex> mesh;
    constexpr std::size_t maxVertices = 600'000;
    for (const auto& edge : model.boundary)
    {
        if (edge.axis)
            continue;
        const auto* arc = std::get_if<MeridianArc>(&edge.curve);
        const auto count = arc ? samples(std::abs(arc->signedSweepRadians), arcRadius(*arc), error, 4, 64) : 1;
        if (mesh.size() + 6 * std::size_t(ringCount) * std::size_t(count) > maxVertices)
            return {};
        for (int j = 0; j < count; ++j)
        {
            const auto a = sweepPoint(edge.curve, double(j) / count);
            const auto b = sweepPoint(edge.curve, double(j + 1) / count);
            for (int i = 0; i < ringCount; ++i)
            {
                const auto p0 = vertex(a, ring[i], arc != nullptr), p1 = vertex(a, ring[i + 1], arc != nullptr);
                const auto q0 = vertex(b, ring[i], arc != nullptr), q1 = vertex(b, ring[i + 1], arc != nullptr);
                // A zero-radius ring is a point. Only its nondegenerate fan
                // triangle is drawn; the R=0 closure creates no surface.
                if (b.position.r > 0)
                    mesh.insert(mesh.end(), {p0, q0, q1});
                if (a.position.r > 0)
                    mesh.insert(mesh.end(), {p0, q1, p1});
            }
        }
    }
    return mesh;
}

class RevolutionCanvas final : public QOpenGLWidget, protected QOpenGLFunctions
{
  public:
    explicit RevolutionCanvas(QWidget* parent) : QOpenGLWidget(parent)
    {
        setObjectName("analyticStepRevolvedCanvas");
        setAccessibleName(tr("3D-предпросмотр геометрии STEP"));
        setToolTip(tr("Левая кнопка: вращение. Двойной щелчок: исходный вид."));
        auto surface = format();
        surface.setDepthBufferSize(24);
        surface.setSamples(4);
        setFormat(surface);
        resetView();
    }

    ~RevolutionCanvas() override
    {
        if (context() && context()->isValid())
        {
            makeCurrent();
            buffer.destroy();
            shader.removeAllShaders();
            doneCurrent();
        }
    }

    void setModel(const std::shared_ptr<const DisplayModel>& value, bool reset = true)
    {
        mesh = value ? revolve(*value) : std::vector<MeshVertex>{};
        needsUpload = true;
        if (reset)
            resetView();
        else
            update();
    }
    bool usable() const { return isValid() && available && !mesh.empty(); }

  protected:
    void initializeGL() override
    {
        initializeOpenGLFunctions();
        constexpr auto vertex = R"(
            attribute vec3 position, normal;
            attribute float isFillet;
            uniform mat4 projection;
            uniform mat3 normalMatrix;
            varying vec3 n;
            varying float fillet;
            void main() {
                n = normalMatrix * normal;
                fillet = isFillet;
                gl_Position = projection * vec4(position, 1.0);
            })";
        constexpr auto fragment = R"(
            varying vec3 n;
            varying float fillet;
            uniform vec3 unmarked, highlighted;
            void main() {
                float light = .43 + .57 * max(0.0, dot(normalize(n), normalize(vec3(-.25,.68,1.0))));
                gl_FragColor = vec4(mix(unmarked, highlighted, fillet) * light, 1.0);
            })";
        available = shader.addShaderFromSourceCode(QOpenGLShader::Vertex, vertex) &&
                    shader.addShaderFromSourceCode(QOpenGLShader::Fragment, fragment);
        if (!available)
            return;
        shader.bindAttributeLocation("position", 0);
        shader.bindAttributeLocation("normal", 1);
        shader.bindAttributeLocation("isFillet", 2);
        available = shader.link() && buffer.create();
        needsUpload = true;
    }

    void paintGL() override
    {
        const auto bg = paper();
        glClearColor(bg.redF(), bg.greenF(), bg.blueF(), 1.f);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        if (!available || mesh.empty())
            return;
        glEnable(GL_DEPTH_TEST);
        const float aspect = float(std::max(1, width())) / float(std::max(1, height()));
        const float h = 1.24f / std::min(1.f, aspect);
        QMatrix4x4 model, projection;
        model.rotate(rotation);
        projection.ortho(-aspect * h, aspect * h, -h, h, .1f, 10.f);
        projection.translate(0, 0, -3.2f);
        projection *= model;
        const auto accent = rapidColor();
        shader.bind();
        shader.setUniformValue("projection", projection);
        shader.setUniformValue("normalMatrix", model.normalMatrix());
        shader.setUniformValue("unmarked", dark() ? QVector3D(.78f, .8f, .83f) : QVector3D(.60f, .63f, .67f));
        shader.setUniformValue("highlighted", QVector3D(accent.redF(), accent.greenF(), accent.blueF()));
        buffer.bind();
        if (needsUpload)
        {
            buffer.allocate(mesh.data(), int(mesh.size() * sizeof(MeshVertex)));
            needsUpload = false;
        }
        for (int attr : {0, 1, 2})
            shader.enableAttributeArray(attr);
        shader.setAttributeBuffer(0, GL_FLOAT, offsetof(MeshVertex, point), 3, sizeof(MeshVertex));
        shader.setAttributeBuffer(1, GL_FLOAT, offsetof(MeshVertex, normal), 3, sizeof(MeshVertex));
        shader.setAttributeBuffer(2, GL_FLOAT, offsetof(MeshVertex, fillet), 1, sizeof(MeshVertex));
        glDrawArrays(GL_TRIANGLES, 0, int(mesh.size()));
        for (int attr : {0, 1, 2})
            shader.disableAttributeArray(attr);
        buffer.release();
        shader.release();
        glDisable(GL_DEPTH_TEST);
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (e->button() != Qt::LeftButton)
            return;
        press = e->position();
        initialRotation = rotation;
        e->accept();
    }
    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!e->buttons().testFlag(Qt::LeftButton))
            return;
        const auto dist = e->position() - press;
        const auto degrees = 180. / std::max(1, std::min(width(), height()));
        rotation = (QQuaternion::fromEulerAngles(float(dist.y() * degrees), float(dist.x() * degrees), 0.f) *
                    initialRotation).normalized();
        update();
        e->accept();
    }
    void mouseDoubleClickEvent(QMouseEvent* e) override
    {
        if (e->button() == Qt::LeftButton)
            resetView();
    }

  private:
    void resetView()
    {
        rotation = QQuaternion::fromEulerAngles(17.f, -25.f, 0.f);
        initialRotation = rotation;
        update();
    }
    QOpenGLBuffer buffer;
    QOpenGLShaderProgram shader;
    std::vector<MeshVertex> mesh;
    bool available = false, needsUpload = true;
    QPointF press;
    QQuaternion rotation, initialRotation;
};

// Keep spin-box validation and the normal Qt text caret, but use an explicit
// commit. Losing focus, changing tabs and entering a draft never alter a part.
class TrialRadiusInput final : public QDoubleSpinBox
{
  public:
    explicit TrialRadiusInput(QWidget* parent) : QDoubleSpinBox(parent)
    {
        setObjectName("analyticStepTrialRadius");
        setAccessibleName(tr("Пробный радиус скругления в миллиметрах"));
        setButtonSymbols(QAbstractSpinBox::NoButtons);
        setDecimals(6);
        setRange(-1.e6, 1.e6);
        auto language = QLocale(QLocale::Russian, QLocale::Russia);
        language.setNumberOptions(QLocale::OmitGroupSeparator | QLocale::RejectGroupSeparator);
        setLocale(language);
        setKeyboardTracking(false);
        setFixedWidth(86);
    }

    std::function<void()> apply, cancel;

    void showValue(double radius)
    {
        setValue(radius);
        lineEdit()->setText(textFromValue(value()));
    }

    std::optional<double> draft() const
    {
        bool ok = false;
        const auto radius = locale().toDouble(normalize(cleanText()), &ok);
        return ok && std::isfinite(radius) ? std::optional<double>(radius) : std::nullopt;
    }

  protected:
    bool event(QEvent* event) override
    {
        const auto handled = QDoubleSpinBox::event(event);
        // Same Qt-stylesheet workaround as DecimalEdit's buttonless editor.
        if (event->type() == QEvent::Resize || event->type() == QEvent::Show ||
            event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange)
            lineEdit()->setGeometry(rect().adjusted(6, 0, -1, 0));
        return handled;
    }
    QValidator::State validate(QString& input, int& caret) const override
    {
        auto russian = normalize(input);
        return QDoubleSpinBox::validate(russian, caret);
    }
    QString textFromValue(double value) const override { return localized(value, 6); }
    double valueFromText(const QString& text) const override
    {
        return QDoubleSpinBox::valueFromText(normalize(text));
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
        {
            if (apply)
                apply();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Escape)
        {
            if (cancel)
                cancel();
            event->accept();
            return;
        }
        QDoubleSpinBox::keyPressEvent(event);
    }

  private:
    static QString normalize(QString text) { return text.replace('.', ','); }
};
} // namespace

struct AnalyticStepView::State
{
    std::shared_ptr<const DisplayModel> model;
    QStackedWidget* stack = nullptr;
    SectionCanvas* section = nullptr;
    RevolutionCanvas* revolution = nullptr;
    QToolButton *view2D = nullptr, *view3D = nullptr;
    QLabel *location = nullptr, *notice = nullptr, *trialFeedback = nullptr;
    QWidget* trialControls = nullptr;
    TrialRadiusInput* radius = nullptr;
    std::optional<MeridianProfile> source, displayed;
    std::string trialEdge;
    double sourceRadius = 0, shownRadius = 0, maximumExclusiveRadius = 0;
};

AnalyticStepView::AnalyticStepView(QWidget* parent) : QWidget(parent), d(std::make_unique<State>())
{
    setObjectName("analyticStepProfilePreview");
    setAccessibleName(tr("Профиль STEP, только просмотр"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* switches = new QHBoxLayout;
    auto* caption = new QLabel(tr("Профиль STEP · только просмотр"), this);
    caption->setTextFormat(Qt::PlainText);
    switches->addWidget(caption);
    switches->addStretch();
    auto* group = new QButtonGroup(this);
    const auto mode = [&](const QString& name, const QString& text, const QString& access, bool threeD)
    {
        auto* button = new QToolButton(this);
        button->setObjectName(name);
        button->setText(text);
        button->setAccessibleName(access);
        button->setCheckable(true);
        group->addButton(button);
        switches->addWidget(button);
        connect(button, &QToolButton::clicked, this, [this, threeD] { showRevolution(threeD); });
        return button;
    };
    d->view2D = mode("analyticStepShow2D", "2D", tr("Показать точное сечение STEP"), false);
    d->view3D = mode("analyticStepShow3D", "3D", tr("Показать 3D-предпросмотр STEP"), true);
    layout->addLayout(switches);

    d->stack = new QStackedWidget(this);
    d->section = new SectionCanvas(d->stack);
    d->stack->addWidget(d->section);
    layout->addWidget(d->stack, 1);
    d->trialControls = new QWidget(this);
    auto* radiusPanel = new QVBoxLayout(d->trialControls);
    radiusPanel->setContentsMargins(0, 0, 0, 0);
    radiusPanel->setSpacing(3);
    auto* row = new QHBoxLayout;
    auto* trialLabel = new QLabel(tr("Пробный радиус, мм"), d->trialControls);
    d->radius = new TrialRadiusInput(d->trialControls);
    trialLabel->setBuddy(d->radius);
    auto* apply = new QPushButton(tr("Показать"), d->trialControls);
    apply->setObjectName("analyticStepApplyRadius");
    auto* reset = new QPushButton(tr("Сбросить"), d->trialControls);
    reset->setObjectName("analyticStepResetRadius");
    row->addWidget(trialLabel);
    row->addWidget(d->radius);
    row->addWidget(apply);
    row->addWidget(reset);
    row->addStretch();
    radiusPanel->addLayout(row);
    d->trialFeedback = new QLabel(d->trialControls);
    d->trialFeedback->setObjectName("analyticStepRadiusFeedback");
    d->trialFeedback->setTextFormat(Qt::PlainText);
    d->trialFeedback->setWordWrap(true);
    radiusPanel->addWidget(d->trialFeedback);
    layout->addWidget(d->trialControls);
    connect(apply, &QPushButton::clicked, this, &AnalyticStepView::applyRadius);
    connect(reset, &QPushButton::clicked, this, &AnalyticStepView::restoreRadius);
    d->radius->apply = [this] { applyRadius(); };
    d->radius->cancel = [this]
    {
        d->radius->showValue(d->shownRadius);
        showRadiusFeedback();
    };

    d->location = new QLabel(this);
    d->location->setTextFormat(Qt::PlainText);
    d->location->setWordWrap(true);
    layout->addWidget(d->location);

    d->notice = new QLabel(tr("3D-просмотр недоступен. Контур открыт в 2D."), this);
    d->notice->setTextFormat(Qt::PlainText);
    d->notice->setWordWrap(true);
    d->notice->hide();
    layout->addWidget(d->notice);
    clear();
}

AnalyticStepView::~AnalyticStepView() = default;

QSize AnalyticStepView::sizeHint() const
{
    return {680, 328};
}

bool AnalyticStepView::setProfile(const MeridianProfile& profile)
{
    clear();
    d->model = displayModel(profile);
    if (!d->model)
        return false;
    d->displayed = profile;
    d->section->setModel(d->model);
    d->view3D->setEnabled(true);

    const compute::MeridianEdge* candidate = nullptr;
    for (const auto& edge : profile.outer())
        if (std::holds_alternative<MeridianArc>(edge.curve))
        {
            if (candidate)
                return true; // One source edge, one isolated operation.
            candidate = &edge;
        }
    if (!candidate)
        return true;
    const auto radius = arcRadius(std::get<MeridianArc>(candidate->curve));
    const auto original = compute::trialMeridianFilletRadius(profile, candidate->id, radius);
    if (original.profile && radius <= d->radius->maximum())
    {
        d->source = profile;
        d->trialEdge = candidate->id;
        d->sourceRadius = d->shownRadius = radius;
        d->maximumExclusiveRadius = original.maximumExclusiveRadius;
        d->radius->showValue(radius);
        d->radius->setToolTip(tr("Исходный радиус: %1 мм. Пробный радиус меньше %2 мм.")
                                 .arg(localized(radius, 6), localized(d->maximumExclusiveRadius, 6)));
        showRadiusFeedback();
        d->trialControls->show();
    }
    return true;
}

bool AnalyticStepView::showVerifiedDraft(const MeridianProfile& edited, std::string_view edgeId, double radius)
{
    return d->source && d->trialEdge == edgeId && showRadiusGeometry(edited, radius);
}

std::optional<AnalyticStepView::RadiusEdit> AnalyticStepView::radiusEdit() const
{
    if (!d->source || !d->displayed)
        return {};
    return RadiusEdit{d->trialEdge, d->shownRadius};
}

const MeridianProfile* AnalyticStepView::displayedProfile() const
{
    return d->displayed ? &*d->displayed : nullptr;
}

void AnalyticStepView::clear()
{
    d->model.reset();
    d->source.reset();
    d->displayed.reset();
    d->trialEdge.clear();
    d->sourceRadius = d->shownRadius = d->maximumExclusiveRadius = 0;
    d->trialControls->hide();
    d->trialFeedback->clear();
    d->section->setModel({});
    if (d->revolution)
        d->revolution->setModel({});
    d->view3D->setEnabled(false);
    showRevolution(false);
}

bool AnalyticStepView::showRadiusGeometry(const MeridianProfile& profile, double radius)
{
    auto shown = displayModel(profile);
    if (!shown)
        return false;
    d->model = std::move(shown);
    d->displayed = profile;
    d->section->setModel(d->model);
    if (d->revolution)
        d->revolution->setModel(d->model, false);
    const bool changed = d->shownRadius != radius;
    d->shownRadius = radius;
    d->radius->showValue(radius);
    showRadiusFeedback();
    if (changed)
        Q_EMIT geometryChanged();
    return true;
}

void AnalyticStepView::applyRadius()
{
    if (!d->source)
        return;
    const auto radius = d->radius->draft();
    if (!radius || !(*radius > 0))
    {
        showRadiusFeedback(tr("Введите положительный радиус."));
        return;
    }
    if (*radius == d->shownRadius)
    {
        d->radius->showValue(d->shownRadius);
        showRadiusFeedback();
        return;
    }
    const auto result = compute::trialMeridianFilletRadius(*d->source, d->trialEdge, *radius);
    if (result.profile && showRadiusGeometry(*result.profile, *radius))
        return;

    if (result.issue == compute::MeridianFilletEditIssueCode::ConsumesStraight)
        showRadiusFeedback(tr("Радиус должен быть меньше %1 мм: иначе исчезнет соседний участок.")
                               .arg(localized(result.maximumExclusiveRadius, 6)));
    else
        showRadiusFeedback(tr("При этом радиусе скругление не проходит проверку. Чертёж не изменён."));
}

void AnalyticStepView::restoreRadius()
{
    if (d->source)
        showRadiusGeometry(*d->source, d->sourceRadius);
}

void AnalyticStepView::showRadiusFeedback(const QString& issue)
{
    const auto shown = localized(d->shownRadius, 6);
    if (!issue.isEmpty())
        d->trialFeedback->setText(tr("На экране R%1 мм. %2").arg(shown, issue));
    else if (d->shownRadius == d->sourceRadius)
        d->trialFeedback->setText(tr("На экране исходный R%1 мм.").arg(shown));
    else
        d->trialFeedback->setText(tr("На экране пробный R%1 мм. Исходный R%2 мм не изменён.")
                                      .arg(shown, localized(d->sourceRadius, 6)));
}

void AnalyticStepView::showRevolution(bool enabled)
{
    d->notice->hide();
    if (!enabled || !d->model)
    {
        d->stack->setCurrentWidget(d->section);
        d->view2D->setChecked(true);
        d->location->setText(tr("Локальные Z и R, мм. Ноль по торцу CAD, не ноль станка."));
        return;
    }
    if (!d->revolution)
    {
        d->revolution = new RevolutionCanvas(d->stack);
        d->stack->addWidget(d->revolution);
    }
    d->revolution->setModel(d->model);
    d->stack->setCurrentWidget(d->revolution);
    d->view3D->setChecked(true);
    d->location->setText(tr("Модель вращения STEP. Сетка только для изображения."));
    checkRevolution();
}

void AnalyticStepView::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    if (d->revolution && d->stack->currentWidget() == d->revolution)
        checkRevolution();
}

void AnalyticStepView::checkRevolution()
{
    // Qt allocates the real context only when the widget is shown.
    QTimer::singleShot(150, this, [this]
    {
        if (isVisible() && d->stack->currentWidget() == d->revolution && !d->revolution->usable())
        {
            showRevolution(false);
            d->notice->show();
        }
    });
}
} // namespace pf::ui
