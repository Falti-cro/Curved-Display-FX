#include "pinfx-preview-overlay.hpp"

#include <obs-module.h>
#include <obs.h>

#include <QApplication>
#include <QFormLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace {
constexpr int kPollIntervalMs = 250;
constexpr const char *kFilterId = "3d_pinfx_filter";
constexpr const char *kFilterName = "3D PinFX";

struct Corner {
    double x;
    double y;
};

std::array<Corner, 4> readCorners(obs_source_t *filter)
{
    std::array<Corner, 4> result{{
        {0.0, 0.0}, {1.0, 0.0}, {1.0, 1.0}, {0.0, 1.0}
    }};
    obs_data_t *settings = obs_source_get_settings(filter);
    static const char *names[4][2] = {
        {"corner_tl_x", "corner_tl_y"},
        {"corner_tr_x", "corner_tr_y"},
        {"corner_br_x", "corner_br_y"},
        {"corner_bl_x", "corner_bl_y"}
    };
    for (int i = 0; i < 4; ++i) {
        result[i].x = obs_data_get_double(settings, names[i][0]);
        result[i].y = obs_data_get_double(settings, names[i][1]);
    }
    obs_data_release(settings);
    return result;
}

void writeCorners(obs_source_t *filter, const std::array<Corner, 4> &corners)
{
    static const char *names[4][2] = {
        {"corner_tl_x", "corner_tl_y"},
        {"corner_tr_x", "corner_tr_y"},
        {"corner_br_x", "corner_br_y"},
        {"corner_bl_x", "corner_bl_y"}
    };
    obs_data_t *settings = obs_source_get_settings(filter);
    for (int i = 0; i < 4; ++i) {
        obs_data_set_double(settings, names[i][0], corners[i].x);
        obs_data_set_double(settings, names[i][1], corners[i].y);
    }
    obs_source_update(filter, settings);
    obs_data_release(settings);
}

class CornerPinEditor final : public QWidget {
public:
    explicit CornerPinEditor(obs_source_t *filter, QWidget *parent = nullptr)
        : QWidget(parent), filter_(obs_source_get_ref(filter)),
          corners_(readCorners(filter))
    {
        setObjectName(QStringLiteral("PinFXCornerPinEditor"));
        setMinimumHeight(230);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setMouseTracking(true);
        setToolTip(QStringLiteral("Drag the four yellow corners to set the perspective"));
    }

    ~CornerPinEditor() override
    {
        if (filter_)
            obs_source_release(filter_);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.fillRect(rect(), QColor(28, 30, 34));

        const QRectF area = canvasRect();
        p.setPen(QPen(QColor(95, 100, 108), 1, Qt::DashLine));
        p.drawRect(area);

        std::array<QPointF, 4> points;
        for (int i = 0; i < 4; ++i)
            points[i] = QPointF(area.left() + corners_[i].x * area.width(),
                                area.top() + corners_[i].y * area.height());

        p.setPen(QPen(QColor(255, 205, 35), 2.0));
        for (int i = 0; i < 4; ++i)
            p.drawLine(points[i], points[(i + 1) % 4]);

        for (const QPointF &point : points) {
            p.setPen(QPen(QColor(25, 25, 25), 1));
            p.setBrush(QColor(255, 205, 35));
            p.drawEllipse(point, 6.5, 6.5);
        }

        p.setPen(QColor(210, 214, 220));
        p.drawText(QRectF(8, height() - 24, width() - 16, 18),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   QStringLiteral("Drag corners to adjust perspective"));
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton)
            return;
        const QRectF area = canvasRect();
        const QPointF pos = event->position();
        double best = 15.0 * 15.0;
        int found = -1;
        for (int i = 0; i < 4; ++i) {
            const QPointF point(area.left() + corners_[i].x * area.width(),
                                area.top() + corners_[i].y * area.height());
            const double dx = point.x() - pos.x();
            const double dy = point.y() - pos.y();
            const double distance = dx * dx + dy * dy;
            if (distance < best) {
                best = distance;
                found = i;
            }
        }
        dragging_ = found;
        if (dragging_ >= 0)
            event->accept();
        else
            event->ignore();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (dragging_ < 0 || !filter_)
            return;
        const QRectF area = canvasRect();
        corners_[dragging_].x = std::clamp(
            (event->position().x() - area.left()) / area.width(), 0.0, 1.0);
        corners_[dragging_].y = std::clamp(
            (event->position().y() - area.top()) / area.height(), 0.0, 1.0);
        writeCorners(filter_, corners_);
        update();
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && dragging_ >= 0) {
            dragging_ = -1;
            event->accept();
            return;
        }
        event->ignore();
    }

private:
    QRectF canvasRect() const
    {
        constexpr qreal margin = 18.0;
        constexpr qreal aspect = 16.0 / 9.0;
        qreal w = std::max<qreal>(1.0, width() - 2.0 * margin);
        qreal h = w / aspect;
        if (h > height() - 2.0 * margin - 20.0) {
            h = height() - 2.0 * margin - 20.0;
            w = h * aspect;
        }
        return QRectF((width() - w) / 2.0, margin, w, h);
    }

    obs_source_t *filter_ = nullptr;
    std::array<Corner, 4> corners_{};
    int dragging_ = -1;
};
} // namespace

PinFXPreviewOverlay::PinFXPreviewOverlay(QObject *parent) : QObject(parent)
{
    scanTimer.setInterval(kPollIntervalMs);
    connect(&scanTimer, &QTimer::timeout, this, [this] { tick(); });
}

PinFXPreviewOverlay::~PinFXPreviewOverlay()
{
    scanTimer.stop();
    if (targetSource)
        obs_source_release(targetSource);
}

void PinFXPreviewOverlay::start()
{
    tick();
    scanTimer.start();
}

void PinFXPreviewOverlay::setEditTarget(obs_source_t *source, bool enabled)
{
    if (targetSource != source) {
        if (targetSource)
            obs_source_release(targetSource);
        targetSource = source ? obs_source_get_ref(source) : nullptr;
        propertiesContainer.clear();
        editor.clear();
    }
    editMode = enabled;
    tick();
}

void PinFXPreviewOverlay::clearEditTarget(obs_source_t *source)
{
    if (targetSource == source)
        setEditTarget(nullptr, false);
}

void PinFXPreviewOverlay::tick()
{
    if (!editMode || !targetSource) {
        if (editor)
            editor->hide();
        return;
    }

    const QString sourceName = QString::fromUtf8(obs_source_get_name(targetSource));
    QWidget *matchedWindow = nullptr;
    for (QWidget *window : QApplication::topLevelWidgets()) {
        if (window->isVisible() &&
            QString::fromLatin1(window->metaObject()->className()) ==
                QStringLiteral("OBSBasicFilters") &&
            window->windowTitle().contains(sourceName, Qt::CaseSensitive)) {
            matchedWindow = window;
            break;
        }
    }
    filtersWindow = matchedWindow;
    if (!filtersWindow) {
        if (editor)
            editor->hide();
        return;
    }

    obs_source_t *filter = obs_source_get_filter_by_name(targetSource, kFilterName);
    if (!filter)
        return;
    const bool valid = std::strcmp(obs_source_get_id(filter), kFilterId) == 0;
    if (!valid) {
        obs_source_release(filter);
        return;
    }

    QWidget *container = nullptr;
    const auto containers = filtersWindow->findChildren<QWidget *>(
        QStringLiteral("PropertiesContainer"));
    if (!containers.isEmpty())
        container = containers.first();

    if (container && (container != propertiesContainer || !editor)) {
        if (editor)
            editor->deleteLater();
        propertiesContainer = container;
        auto *layout = qobject_cast<QFormLayout *>(container->layout());
        if (layout) {
            auto *cornerEditor = new CornerPinEditor(filter, container);
            layout->addRow(QStringLiteral("Corner Pin"), cornerEditor);
            editor = cornerEditor;
            blog(LOG_INFO, "[3d-pinfx] Corner Pin editor inserted into OBS Properties view");
        }
    }

    if (editor)
        editor->setVisible(container && container == propertiesContainer);

    obs_source_release(filter);
}
