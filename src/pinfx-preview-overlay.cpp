#include "pinfx-preview-overlay.hpp"

#include <obs-module.h>
#include <obs.h>
#include <obs-frontend-api.h>
#include <graphics/matrix4.h>
#include <graphics/vec4.h>

#include <QApplication>
#include <QDialog>
#include <QEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QWidget>

#include <windows.h>
#include "window-basic-preview.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace {
constexpr int kPollIntervalMs = 100;
constexpr int kPreviewEdgeSize = 10;
constexpr double kLineWidth = 1.5;
constexpr int kHandleRadius = 8;
constexpr const char *kFilterId = "3d_pinfx_filter";

QRect canvasRectFor(QWidget *preview)
{
    if (!preview)
        return {};

    obs_video_info vi{};
    if (!obs_get_video_info(&vi) || !vi.base_width || !vi.base_height)
        return {};

    // Use the same public preview settings OBSBasic::ResizePreview uses.
    // OBS 28.1.2 computes this viewport in physical pixels.
    auto *obsPreview = reinterpret_cast<OBSBasicPreview *>(preview);
    const double dpr = preview->devicePixelRatioF();
    const int pixelWidth = qRound(preview->width() * dpr);
    const int pixelHeight = qRound(preview->height() * dpr);
    const int availableWidth = std::max(1, pixelWidth - 2 * kPreviewEdgeSize);
    const int availableHeight = std::max(1, pixelHeight - 2 * kPreviewEdgeSize);

    double scale = 0.0;
    double x = 0.0;
    double y = 0.0;

    if (obsPreview->IsFixedScaling()) {
        // Preview Scaling -> Canvas: retain the selected zoom and pan.
        scale = obsPreview->GetScalingAmount();
        x = (availableWidth - double(vi.base_width) * scale) / 2.0 +
            obsPreview->GetScrollX() + kPreviewEdgeSize;
        y = (availableHeight - double(vi.base_height) * scale) / 2.0 +
            obsPreview->GetScrollY() + kPreviewEdgeSize;
    } else {
        // Preview Scaling -> Scale to Window: fit the canvas in the viewport.
        scale = std::min(double(availableWidth) / vi.base_width,
                         double(availableHeight) / vi.base_height);
        x = (availableWidth - double(vi.base_width) * scale) / 2.0 +
            kPreviewEdgeSize;
        y = (availableHeight - double(vi.base_height) * scale) / 2.0 +
            kPreviewEdgeSize;
    }

    return QRect(qRound(x / dpr), qRound(y / dpr),
                 qRound(double(vi.base_width) * scale / dpr),
                 qRound(double(vi.base_height) * scale / dpr));
}
QPoint pointInCanvas(const QPointF &point, const QRect &rect)
{
    // points are normalized to the OBS canvas, while the overlay covers the
    // complete preview widget. Include the canvas' offset inside that widget.
    return QPoint(rect.x() + qRound(point.x() * rect.width()),
                  rect.y() + qRound(point.y() * rect.height()));
}

struct SelectionCheck {
    obs_source_t *target = nullptr;
    bool selected = false;
    bool verbose = false;
    std::array<QPointF, 4> *corners = nullptr;
};

bool transformSceneItem(obs_sceneitem_t *item, std::array<QPointF, 4> &corners)
{
    if (!item)
        return false;

    obs_video_info vi{};
    if (!obs_get_video_info(&vi) || !vi.base_width || !vi.base_height)
        return false;

    // OBS draws the red selection outline from box_transform, using the
    // normalized unit square. Use that exact transform so PinFX handles
    // coincide with OBS's four red selection corners, including bounds,
    // alignment and rotation.
    matrix4 transform{};
    obs_sceneitem_get_box_transform(item, &transform);

    const std::array<vec3, 4> local = {{
        {{0.0f, 0.0f, 0.0f}},
        {{1.0f, 0.0f, 0.0f}},
        {{1.0f, 1.0f, 0.0f}},
        {{0.0f, 1.0f, 0.0f}}
    }};

    for (size_t i = 0; i < local.size(); ++i) {
        vec3 transformed{};
        vec3_transform(&transformed, &local[i], &transform);
        const double x = double(transformed.x) / vi.base_width;
        const double y = double(transformed.y) / vi.base_height;
        corners[i] = QPointF(std::clamp(x, 0.0, 1.0),
                             std::clamp(y, 0.0, 1.0));
    }
    return true;
}

bool checkSelected(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
    auto *check = static_cast<SelectionCheck *>(param);
    obs_source_t *itemSource = obs_sceneitem_get_source(item);
    const bool selected = obs_sceneitem_selected(item);

    if (check->verbose) {
        blog(LOG_INFO,
             "[3d-pinfx] SCENE ITEM source='%s' selected=%s target_match=%s",
             itemSource ? obs_source_get_name(itemSource) : "(null)",
             selected ? "true" : "false",
             itemSource == check->target ? "true" : "false");
    }

    if (selected && itemSource == check->target) {
        check->selected = true;
        if (check->corners)
            transformSceneItem(item, *check->corners);
        return false;
    }
    return true;
}

bool targetIsSelected(obs_source_t *target,
                      std::array<QPointF, 4> *corners = nullptr)
{
    static obs_source_t *lastScene = nullptr;
    static obs_source_t *lastTarget = nullptr;
    static bool lastResult = false;
    static bool haveLast = false;

    if (!target)
        return false;

    const bool studioMode = obs_frontend_preview_program_mode_active();
    obs_source_t *sceneSource = studioMode
        ? obs_frontend_get_current_preview_scene()
        : obs_frontend_get_current_scene();

    if (!sceneSource) {
        if (!haveLast || lastResult || lastTarget != target)
            blog(LOG_WARNING,
                 "[3d-pinfx] SELECTION: no scene returned (studio_mode=%s target='%s')",
                 studioMode ? "true" : "false", obs_source_get_name(target));
        lastScene = nullptr;
        lastTarget = target;
        lastResult = false;
        haveLast = true;
        return false;
    }

    obs_scene_t *scene = obs_scene_from_source(sceneSource);
    const bool changed = !haveLast || lastScene != sceneSource || lastTarget != target;
    if (changed) {
        blog(LOG_INFO,
             "[3d-pinfx] SELECTION CHECK scene='%s' studio_mode=%s target='%s'",
             obs_source_get_name(sceneSource), studioMode ? "true" : "false",
             obs_source_get_name(target));
    }

    SelectionCheck check{target, false, changed, corners};
    if (scene)
        obs_scene_enum_items(scene, checkSelected, &check);

    if (!haveLast || check.selected != lastResult || changed) {
        QWidget *active = QApplication::activeWindow();
        QWidget *focus = QApplication::focusWidget();
        blog(LOG_INFO,
             "[3d-pinfx] SELECTION TRANSITION target='%s' selected=%s activeWindow='%s' activeClass='%s' focus='%s' focusClass='%s'",
             obs_source_get_name(target), check.selected ? "true" : "false",
             active ? active->windowTitle().toUtf8().constData() : "(null)",
             active ? active->metaObject()->className() : "(null)",
             focus ? focus->objectName().toUtf8().constData() : "(null)",
             focus ? focus->metaObject()->className() : "(null)");
    }

    lastScene = sceneSource;
    lastTarget = target;
    lastResult = check.selected;
    haveLast = true;
    obs_source_release(sceneSource);
    return check.selected;
}

bool filterIsEnabled(obs_source_t *source)
{
    static obs_source_t *lastSource = nullptr;
    static int lastState = -1;

    if (!source)
        return false;

    obs_source_t *filter = obs_source_get_filter_by_name(source, "3D PinFX");
    const bool exists = filter != nullptr;
    const bool enabled = exists && obs_source_enabled(filter);
    const char *id = exists ? obs_source_get_id(filter) : "(missing)";
    const bool valid = enabled && std::strcmp(id, kFilterId) == 0;
    const int state = !exists ? 0 : (!enabled ? 1 : (valid ? 2 : 3));

    if (source != lastSource || state != lastState) {
        blog(LOG_INFO,
             "[3d-pinfx] FILTER STATE parent='%s' found=%s enabled=%s id='%s' valid=%s",
             obs_source_get_name(source), exists ? "true" : "false",
             enabled ? "true" : "false", id, valid ? "true" : "false");
        lastSource = source;
        lastState = state;
    }

    if (filter)
        obs_source_release(filter);
    return valid;
}

QWidget *activeFiltersWindowMatches(obs_source_t *source)
{
    if (!source)
        return nullptr;

    // Do not require the Filters dialog to remain the active window.
    // The preview overlay is a separate native window; Windows may activate
    // its owner (OBS main window) on the first mouse click even when the
    // overlay has WS_EX_NOACTIVATE. The dialog remains visible and valid.
    const QString sourceName = QString::fromUtf8(obs_source_get_name(source));
    QWidget *match = nullptr;

    for (QWidget *window : QApplication::topLevelWidgets()) {
        if (!window || !window->isVisible())
            continue;

        const QString className =
            QString::fromLatin1(window->metaObject()->className());
        if (className != QStringLiteral("OBSBasicFilters"))
            continue;

        if (window->windowTitle().contains(sourceName, Qt::CaseSensitive)) {
            match = window;
            break;
        }
    }

    static QWidget *lastWindow = nullptr;
    if (match != lastWindow) {
        blog(LOG_INFO,
             "[3d-pinfx] FILTERS WINDOW visible=%s active=%s title='%s' source='%s' matches=%s",
             match ? "true" : "false",
             match && match->isActiveWindow() ? "true" : "false",
             match ? match->windowTitle().toUtf8().constData() : "(none)",
             obs_source_get_name(source), match ? "true" : "false");
        lastWindow = match;
    }
    return match;
}

class DrawingOverlay final : public QWidget {
public:
    DrawingOverlay(QWidget *owner, std::array<QPointF, 4> *points,
                   std::function<void()> changed)
        : QWidget(owner, Qt::Tool | Qt::FramelessWindowHint |
                            Qt::WindowDoesNotAcceptFocus),
          points_(points), changed_(std::move(changed))
    {
        setObjectName(QStringLiteral("PinFXDrawingOverlay"));
        // This is a separate, non-activating top-level tool window owned by
        // the OBS preview. Windows only supports reliable per-pixel alpha
        // for translucent top-level windows; using WA_TranslucentBackground
        // on an ordinary child widget produced an opaque black rectangle.
        setAttribute(Qt::WA_TranslucentBackground, true);
        setAttribute(Qt::WA_ShowWithoutActivating, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        setAttribute(Qt::WA_OpaquePaintEvent, false);
        setAttribute(Qt::WA_StyledBackground, false);
        setAutoFillBackground(false);
        setFocusPolicy(Qt::NoFocus);
        setMouseTracking(true);
    }

protected:
    bool nativeEvent(const QByteArray &eventType, void *message,
                     qintptr *result) override
    {
        MSG *msg = static_cast<MSG *>(message);
        if (msg) {
            switch (msg->message) {
            case WM_MOUSEACTIVATE:
            case WM_ACTIVATE:
            case WM_ACTIVATEAPP:
            case WM_NCACTIVATE:
            case WM_SETFOCUS:
            case WM_KILLFOCUS:
            case WM_CAPTURECHANGED:
            case WM_CANCELMODE:
                blog(LOG_INFO,
                     "[3d-pinfx] OVERLAY WINMSG id=0x%04X wParam=0x%llX lParam=0x%llX hwnd=%p eventType='%s'",
                     unsigned(msg->message),
                     static_cast<unsigned long long>(msg->wParam),
                     static_cast<unsigned long long>(msg->lParam),
                     msg->hwnd, eventType.constData());
                break;
            default:
                break;
            }
        }
        return QWidget::nativeEvent(eventType, message, result);
    }

    void paintEvent(QPaintEvent *) override
    {
        if (!points_ || width() <= 0 || height() <= 0)
            return;

        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(QPen(QColor(255, 235, 0, 250), kLineWidth));
        painter.setBrush(Qt::NoBrush);

        const QRect area = canvasRect_;
        for (int i = 0; i < 4; ++i) {
            const QPoint a = pointInCanvas((*points_)[i], area);
            const QPoint b = pointInCanvas((*points_)[(i + 1) % 4], area);
            painter.drawLine(a, b);
        }

        painter.setPen(QPen(QColor(55, 45, 0), 1));
        painter.setBrush(QColor(255, 235, 0, 255));
        for (const QPointF &point : *points_) {
            const QPoint center = pointInCanvas(point, area);
            painter.drawEllipse(center, kHandleRadius, kHandleRadius);
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        blog(LOG_INFO,
             "[3d-pinfx] OVERLAY MOUSE PRESS button=%d local=(%.1f,%.1f) global=(%.1f,%.1f) visible=%s activeWindow='%s'",
             int(event->button()), event->position().x(), event->position().y(),
             event->globalPosition().x(), event->globalPosition().y(),
             isVisible() ? "true" : "false",
             QApplication::activeWindow()
                 ? QApplication::activeWindow()->windowTitle().toUtf8().constData()
                 : "(null)");
        if (!points_ || event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }

        const QPointF pos = event->position();
        const QRect area = canvasRect_;
        int nearest = -1;
        double nearestDistance = double(kHandleRadius + 6) * (kHandleRadius + 6);

        for (int i = 0; i < 4; ++i) {
            const QPoint center = pointInCanvas((*points_)[i], area);
            const double dx = pos.x() - center.x();
            const double dy = pos.y() - center.y();
            const double distance = dx * dx + dy * dy;
            if (distance <= nearestDistance) {
                nearest = i;
                nearestDistance = distance;
            }
        }

        if (nearest >= 0) {
            dragging_ = nearest;
            grabMouse();
            event->accept();
            blog(LOG_INFO,
                 "[3d-pinfx] OVERLAY HANDLE HIT index=%d accepted=%s mouseGrabber='%s'",
                 nearest, event->isAccepted() ? "true" : "false",
                 QWidget::mouseGrabber()
                     ? QWidget::mouseGrabber()->objectName().toUtf8().constData()
                     : "(null)");
        } else {
            event->ignore();
            blog(LOG_INFO,
                 "[3d-pinfx] OVERLAY MISS accepted=%s local=(%.1f,%.1f)",
                 event->isAccepted() ? "true" : "false",
                 pos.x(), pos.y());
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (dragging_ < 0 || !points_)
            return;

        const QPointF pos = event->position();
        (*points_)[dragging_] = QPointF(
            std::clamp((pos.x() - canvasRect_.x()) /
                           std::max(1, canvasRect_.width()), 0.0, 1.0),
            std::clamp((pos.y() - canvasRect_.y()) /
                           std::max(1, canvasRect_.height()), 0.0, 1.0));
        update();
        if (changed_)
            changed_();
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        blog(LOG_INFO,
             "[3d-pinfx] OVERLAY MOUSE RELEASE button=%d dragging=%d local=(%.1f,%.1f) global=(%.1f,%.1f)",
             int(event->button()), dragging_, event->position().x(),
             event->position().y(), event->globalPosition().x(),
             event->globalPosition().y());
        if (dragging_ >= 0 && event->button() == Qt::LeftButton) {
            dragging_ = -1;
            releaseMouse();
            event->accept();
            blog(LOG_INFO,
                 "[3d-pinfx] OVERLAY MOUSE RELEASED grabber='%s'",
                 QWidget::mouseGrabber()
                     ? QWidget::mouseGrabber()->objectName().toUtf8().constData()
                     : "(null)");
            return;
        }
        event->ignore();
    }

public:
    void setCanvasRect(const QRect &rect)
    {
        canvasRect_ = rect;
        update();
    }

private:
    QRect canvasRect_;
    std::array<QPointF, 4> *points_ = nullptr;
    std::function<void()> changed_;
    int dragging_ = -1;
};
} // namespace

PinFXPreviewOverlay::PinFXPreviewOverlay(QObject *parent)
    : QObject(parent),
      points{QPointF(0, 0), QPointF(1, 0), QPointF(1, 1), QPointF(0, 1)}
{
    scanTimer.setInterval(kPollIntervalMs);
    connect(&scanTimer, &QTimer::timeout, this, [this] { tick(); });
}

PinFXPreviewOverlay::~PinFXPreviewOverlay()
{
    scanTimer.stop();
    if (qApp)
        qApp->removeEventFilter(this);
    setEditTarget(nullptr, false);
    if (overlay)
        delete overlay.data();
    blog(LOG_INFO, "[3d-pinfx] Preview overlay controller stopped");
}

void PinFXPreviewOverlay::start()
{
    blog(LOG_INFO, "[3d-pinfx] Starting preview/edit-mode monitor");
    if (qApp)
        qApp->installEventFilter(this);
    tick();
    scanTimer.start();
}

void PinFXPreviewOverlay::setEditTarget(obs_source_t *source, bool enabled)
{
    const bool targetChanged = targetSource != source;
    blog(LOG_INFO,
         "[3d-pinfx] EDIT TARGET source='%s' edit_mode=%s target_changed=%s",
         source ? obs_source_get_name(source) : "(null)",
         enabled ? "true" : "false", targetChanged ? "true" : "false");

    if (targetChanged) {
        if (targetSource)
            obs_source_release(targetSource);
        targetSource = source ? obs_source_get_ref(source) : nullptr;
        geometryInitialized = false;
        points = {QPointF(0, 0), QPointF(1, 0), QPointF(1, 1), QPointF(0, 1)};
    }

    editMode = enabled;
    updateVisibility();
}

void PinFXPreviewOverlay::clearEditTarget(obs_source_t *source)
{
    if (targetSource == source)
        setEditTarget(nullptr, false);
}

void PinFXPreviewOverlay::tick()
{
    findPreview();

    std::array<QPointF, 4> initialCorners{};
    const bool selected = targetSource &&
        targetIsSelected(targetSource, geometryInitialized ? nullptr : &initialCorners);

    if (selected && !geometryInitialized) {
        points = initialCorners;
        geometryInitialized = true;
        blog(LOG_INFO,
             "[3d-pinfx] INITIAL GEOMETRY target='%s' TL=(%.4f,%.4f) TR=(%.4f,%.4f) BR=(%.4f,%.4f) BL=(%.4f,%.4f)",
             obs_source_get_name(targetSource),
             points[0].x(), points[0].y(), points[1].x(), points[1].y(),
             points[2].x(), points[2].y(), points[3].x(), points[3].y());
        if (overlay)
            overlay->update();
    }

    const bool filterEnabled = targetSource && filterIsEnabled(targetSource);
    filtersWindow = targetSource ? activeFiltersWindowMatches(targetSource) : nullptr;
    propertyWindowActive = !filtersWindow.isNull();

    // Once the source has been selected and its initial geometry captured,
    // keep the edit target latched for as long as its Filters dialog remains
    // open. Clicking an empty area of the OBS preview normally deselects the
    // scene item; that must not make the corner handles disappear while the
    // user is editing this source's filter.
    targetSelected = filterEnabled &&
        (selected || (geometryInitialized && propertyWindowActive));

    updateVisibility();
}

void PinFXPreviewOverlay::findPreview()
{
    if (preview && preview->isVisible())
        return;

    static bool noPreviewLogged = false;
    for (QWidget *window : QApplication::topLevelWidgets()) {
        const auto widgets = window->findChildren<QWidget *>();
        for (QWidget *widget : widgets) {
            if (QString::fromLatin1(widget->metaObject()->className()) !=
                QStringLiteral("OBSBasicPreview"))
                continue;
            if (!widget->isVisible() || widget->width() <= 100 ||
                widget->height() <= 100)
                continue;

            preview = widget;
            widget->installEventFilter(this);
            createOverlay();
            noPreviewLogged = false;
            blog(LOG_INFO,
                 "[3d-pinfx] Visible OBS preview found: widget=%p size=%dx%d",
                 widget, widget->width(), widget->height());
            return;
        }
    }

    if (!noPreviewLogged) {
        blog(LOG_WARNING, "[3d-pinfx] PREVIEW SEARCH: no visible OBSBasicPreview widget found");
        noPreviewLogged = true;
    }
}

void PinFXPreviewOverlay::createOverlay()
{
    if (!preview || overlay) {
        blog(LOG_WARNING, "[3d-pinfx] OVERLAY CREATE skipped preview=%p overlay=%p",
             preview.data(), overlay.data());
        return;
    }

    // Parent the tool window to the OBS main window, not the preview child.
    // It can then be stacked immediately below the active Filters dialog.
    overlay = new DrawingOverlay(preview->window(), &points, [this] {
        if (overlay)
            overlay->update();
    });
    overlay->hide();

    // A native tool window owned by OBS must never activate OBS (or steal
    // activation from the Filters dialog) when a corner handle is clicked.
    // WS_EX_NOACTIVATE still allows the window to receive mouse messages.
    const HWND overlayHwnd = reinterpret_cast<HWND>(overlay->winId());
    const LONG_PTR exStyle = GetWindowLongPtr(overlayHwnd, GWL_EXSTYLE);
    SetWindowLongPtr(overlayHwnd, GWL_EXSTYLE, exStyle | WS_EX_NOACTIVATE);
    SetWindowPos(overlayHwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER |
                 SWP_NOACTIVATE | SWP_FRAMECHANGED);

    updateOverlayGeometry();

    blog(LOG_INFO,
         "[3d-pinfx] TRANSLUCENT TOP-LEVEL CANVAS OVERLAY CREATED widget=%p global_geometry=%d,%d %dx%d",
         overlay.data(), overlay->x(), overlay->y(),
         overlay->width(), overlay->height());
}

void PinFXPreviewOverlay::updateOverlayGeometry()
{
    if (!preview || !overlay)
        return;

    const QRect canvas = canvasRectFor(preview);
    const QPoint globalTopLeft = preview->mapToGlobal(QPoint(0, 0));
    overlay->setGeometry(QRect(globalTopLeft, preview->size()));
    auto *drawing = static_cast<DrawingOverlay *>(overlay.data());
    drawing->setCanvasRect(canvas);
}

void PinFXPreviewOverlay::updateVisibility()
{
    const bool previewVisible = preview && preview->isVisible();
    const bool show = previewVisible && editMode && targetSource &&
                      targetSelected && propertyWindowActive &&
                      geometryInitialized;

    static bool haveLastVisibility = false;
    static bool lastShow = false;
    if (!haveLastVisibility || show != lastShow) {
        blog(LOG_INFO,
             "[3d-pinfx] VISIBILITY show=%s preview=%s edit_mode=%s target=%s selected_and_enabled=%s filters_window_active=%s geometry_ready=%s",
             show ? "true" : "false", previewVisible ? "true" : "false",
             editMode ? "true" : "false", targetSource ? "present" : "null",
             targetSelected ? "true" : "false",
             propertyWindowActive ? "true" : "false",
             geometryInitialized ? "true" : "false");
        haveLastVisibility = true;
        lastShow = show;
    }

    if (overlay) {
        if (!show) {
            overlay->hide();
        } else {
            if (!overlay->isVisible())
                overlay->show();

            // Keep the transparent overlay directly behind the active
            // OBS Filters dialog, never above it. HWND insertion order is
            // relative to the dialog and does not activate either window.
            if (filtersWindow && filtersWindow->isVisible()) {
                const HWND overlayHwnd = reinterpret_cast<HWND>(overlay->winId());
                const HWND filtersHwnd = reinterpret_cast<HWND>(filtersWindow->winId());
                SetWindowPos(overlayHwnd, filtersHwnd, 0, 0, 0, 0,
                             SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                             SWP_NOOWNERZORDER);
            }
        }
    }
}

bool PinFXPreviewOverlay::eventFilter(QObject *watched, QEvent *event)
{
    QWidget *widget = qobject_cast<QWidget *>(watched);
    const QString className = widget
        ? QString::fromLatin1(widget->metaObject()->className())
        : QString();
    const bool isPreview = widget && widget == preview;
    const bool isOverlay = widget && widget == overlay;
    const bool isFilters = widget &&
        className == QStringLiteral("OBSBasicFilters");
    const bool isMainWindow = widget && widget->isWindow() &&
        className.contains(QStringLiteral("OBSBasic"));
    const bool relevant = isPreview || isOverlay || isFilters || isMainWindow;

    if (relevant) {
        switch (event->type()) {
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick: {
            auto *mouse = static_cast<QMouseEvent *>(event);
            QWidget *active = QApplication::activeWindow();
            QWidget *focus = QApplication::focusWidget();
            blog(LOG_INFO,
                 "[3d-pinfx] QT MOUSE type=%d widget='%s' class='%s' button=%d local=(%.1f,%.1f) global=(%.1f,%.1f) accepted=%s active='%s' activeClass='%s' focus='%s' focusClass='%s'",
                 int(event->type()),
                 widget->objectName().toUtf8().constData(),
                 className.toUtf8().constData(), int(mouse->button()),
                 mouse->position().x(), mouse->position().y(),
                 mouse->globalPosition().x(), mouse->globalPosition().y(),
                 event->isAccepted() ? "true" : "false",
                 active ? active->windowTitle().toUtf8().constData() : "(null)",
                 active ? active->metaObject()->className() : "(null)",
                 focus ? focus->objectName().toUtf8().constData() : "(null)",
                 focus ? focus->metaObject()->className() : "(null)");
            break;
        }
        case QEvent::WindowActivate:
        case QEvent::WindowDeactivate:
        case QEvent::FocusIn:
        case QEvent::FocusOut:
        case QEvent::Show:
        case QEvent::Hide: {
            QWidget *active = QApplication::activeWindow();
            QWidget *focus = QApplication::focusWidget();
            blog(LOG_INFO,
                 "[3d-pinfx] QT STATE type=%d widget='%s' class='%s' visible=%s activeWindow='%s' focus='%s' focusClass='%s'",
                 int(event->type()), widget->objectName().toUtf8().constData(),
                 className.toUtf8().constData(),
                 widget->isVisible() ? "true" : "false",
                 active ? active->windowTitle().toUtf8().constData() : "(null)",
                 focus ? focus->objectName().toUtf8().constData() : "(null)",
                 focus ? focus->metaObject()->className() : "(null)");
            break;
        }
        default:
            break;
        }
    }

    if (isPreview &&
        (event->type() == QEvent::Resize || event->type() == QEvent::Show ||
         event->type() == QEvent::Move)) {
        updateOverlayGeometry();
        updateVisibility();
    }
    return QObject::eventFilter(watched, event);
}
