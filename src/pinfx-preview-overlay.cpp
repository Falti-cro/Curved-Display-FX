#include "pinfx-preview-overlay.hpp"

#include <obs-module.h>
#include <obs.h>
#include <qt-display.hpp>

#include <QApplication>
#include <QMouseEvent>
#include <QPlatformSurfaceEvent>
#include <QWindow>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

namespace {
constexpr int kPollIntervalMs = 150;
constexpr const char *kFilterId = "3d_pinfx_filter";
constexpr const char *kFilterName = "3D PinFX";

struct Corner { double x, y; };
using Corners = std::array<Corner, 4>;

Corners readCorners(obs_source_t *filter)
{
    Corners c{{{0,0},{1,0},{1,1},{0,1}}};
    if (!filter)
        return c;

    obs_data_t *s = obs_source_get_settings(filter);
    const char *keys[4][2] = {
        {"corner_tl_x","corner_tl_y"}, {"corner_tr_x","corner_tr_y"},
        {"corner_br_x","corner_br_y"}, {"corner_bl_x","corner_bl_y"}
    };
    for (int i = 0; i < 4; ++i) {
        c[i].x = obs_data_get_double(s, keys[i][0]);
        c[i].y = obs_data_get_double(s, keys[i][1]);
    }
    obs_data_release(s);
    return c;
}

void writeCorners(obs_source_t *filter, const Corners &c)
{
    if (!filter)
        return;

    obs_data_t *s = obs_source_get_settings(filter);
    const char *keys[4][2] = {
        {"corner_tl_x","corner_tl_y"}, {"corner_tr_x","corner_tr_y"},
        {"corner_br_x","corner_br_y"}, {"corner_bl_x","corner_bl_y"}
    };
    for (int i = 0; i < 4; ++i) {
        obs_data_set_double(s, keys[i][0], c[i].x);
        obs_data_set_double(s, keys[i][1], c[i].y);
    }
    obs_source_update(filter, s);
    obs_data_release(s);
}

struct Rect { double x, y, w, h; };

double zoomCoordinate(double value, double zoom)
{
    return 0.5 + (value - 0.5) * std::clamp(zoom, 0.1, 1.0);
}

double unzoomCoordinate(double value, double zoom)
{
    return 0.5 + (value - 0.5) / std::clamp(zoom, 0.1, 1.0);
}

Rect fittedImageRect(uint32_t sourceW, uint32_t sourceH,
                     uint32_t displayW, uint32_t displayH)
{
    const double sw = std::max(1u, sourceW);
    const double sh = std::max(1u, sourceH);
    const double scale = std::min(displayW / sw, displayH / sh);
    const double w = sw * scale;
    const double h = sh * scale;
    return {(displayW - w) * 0.5, (displayH - h) * 0.5, w, h};
}

struct Vec2 { double x, y; };

void vertex(double x, double y)
{
    gs_vertex2f((float)x, (float)y);
}

void triangle(const Vec2 &a, const Vec2 &b, const Vec2 &c)
{
    vertex(a.x, a.y);
    vertex(b.x, b.y);
    vertex(c.x, c.y);
}

void lineQuad(const Vec2 &a, const Vec2 &b, double thickness)
{
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double length = std::hypot(dx, dy);
    if (length < 0.001)
        return;

    const double nx = -dy / length * thickness * 0.5;
    const double ny =  dx / length * thickness * 0.5;
    const Vec2 p1{a.x + nx, a.y + ny};
    const Vec2 p2{b.x + nx, b.y + ny};
    const Vec2 p3{b.x - nx, b.y - ny};
    const Vec2 p4{a.x - nx, a.y - ny};
    triangle(p1, p2, p3);
    triangle(p1, p3, p4);
}

void circle(const Vec2 &center, double radius)
{
    constexpr int segments = 20;
    constexpr double pi = 3.14159265358979323846;
    for (int i = 0; i < segments; ++i) {
        const double a0 = (2.0 * pi * i) / segments;
        const double a1 = (2.0 * pi * (i + 1)) / segments;
        const Vec2 p0{center.x + std::cos(a0) * radius,
                      center.y + std::sin(a0) * radius};
        const Vec2 p1{center.x + std::cos(a1) * radius,
                      center.y + std::sin(a1) * radius};
        triangle(center, p0, p1);
    }
}

template<typename Draw>
void drawSolid(gs_effect_t *effect, gs_eparam_t *colorParam,
               const struct vec4 &color, Draw draw)
{
    gs_effect_set_vec4(colorParam, &color);
    while (gs_effect_loop(effect, "Solid")) {
        gs_render_start(true);
        draw();
        gs_render_stop(GS_TRIS);
    }
}
}

PinFXPreviewOverlay::PinFXPreviewOverlay(QObject *parent)
    : QObject(parent)
{
    scanTimer.setInterval(kPollIntervalMs);
    connect(&scanTimer, &QTimer::timeout, this, [this] { tick(); });
}

PinFXPreviewOverlay::~PinFXPreviewOverlay()
{
    scanTimer.stop();
    detachDrawCallback();

    if (displayWidget)
        displayWidget->removeEventFilter(this);
    if (displayWindow)
        displayWindow->removeEventFilter(this);

    std::lock_guard<std::mutex> lock(stateMutex);
    if (filterSource)
        obs_source_release(filterSource);
    if (targetSource)
        obs_source_release(targetSource);
    filterSource = nullptr;
    targetSource = nullptr;
}

void PinFXPreviewOverlay::start()
{
    tick();
    scanTimer.start();
}

void PinFXPreviewOverlay::setEditTarget(obs_source *source, bool enabled)
{
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        if (targetSource != source) {
            if (targetSource)
                obs_source_release(targetSource);
            targetSource = source ? obs_source_get_ref(source) : nullptr;
            if (filterSource)
                obs_source_release(filterSource);
            filterSource = nullptr;
            changed = true;
        }
        editMode = enabled;
    }

    if (changed || !enabled)
        detachDrawCallback();
    tick();
}

void PinFXPreviewOverlay::clearEditTarget(obs_source *source)
{
    bool matches = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        matches = targetSource == source;
    }
    if (matches)
        setEditTarget(nullptr, false);
}

void PinFXPreviewOverlay::detachDrawCallback()
{
    obs_display_t *oldDisplay = nullptr;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        oldDisplay = displayHandle;
        displayHandle = nullptr;
    }

    if (oldDisplay)
        obs_display_remove_draw_callback(oldDisplay, drawPreview, this);
}

void PinFXPreviewOverlay::tick()
{
    obs_source_t *target = nullptr;
    bool enabled = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        enabled = editMode;
        if (targetSource)
            target = obs_source_get_ref(targetSource);
    }

    if (!enabled || !target) {
        detachDrawCallback();
        if (target)
            obs_source_release(target);
        return;
    }

    const QString name = QString::fromUtf8(obs_source_get_name(target));
    QWidget *window = nullptr;
    for (QWidget *w : QApplication::topLevelWidgets()) {
        if (w->isVisible() &&
            QString::fromLatin1(w->metaObject()->className()) == "OBSBasicFilters" &&
            w->windowTitle().contains(name, Qt::CaseSensitive)) {
            window = w;
            break;
        }
    }
    filtersWindow = window;
    if (!window) {
        detachDrawCallback();
        obs_source_release(target);
        return;
    }

    obs_source_t *foundFilter =
        obs_source_get_filter_by_name(target, kFilterName);
    if (!foundFilter || std::strcmp(obs_source_get_id(foundFilter), kFilterId) != 0) {
        if (foundFilter)
            obs_source_release(foundFilter);
        detachDrawCallback();
        obs_source_release(target);
        return;
    }

    bool filterChanged = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        if (filterSource != foundFilter) {
            if (filterSource)
                obs_source_release(filterSource);
            filterSource = obs_source_get_ref(foundFilter);
            filterChanged = true;
        }
    }
    if (filterChanged)
        detachDrawCallback();

    OBSQTDisplay *display = nullptr;
    for (QWidget *w : window->findChildren<QWidget *>()) {
        if (QString::fromLatin1(w->metaObject()->className()) == "OBSQTDisplay") {
            display = static_cast<OBSQTDisplay *>(w);
            break;
        }
    }

    QWidget *newWidget = display;
    if (displayWidget != newWidget) {
        if (displayWidget)
            displayWidget->removeEventFilter(this);
        if (displayWindow)
            displayWindow->removeEventFilter(this);
        detachDrawCallback();

        displayWidget = newWidget;
        displayWindow = display ? display->windowHandle() : nullptr;
        if (displayWidget)
            displayWidget->installEventFilter(this);
        if (displayWindow)
            displayWindow->installEventFilter(this);
    }

    obs_display_t *newHandle = display ? display->GetDisplay() : nullptr;
    obs_display_t *currentHandle = nullptr;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        currentHandle = displayHandle;
    }

    if (currentHandle && currentHandle != newHandle)
        detachDrawCallback();

    if (newHandle) {
        bool attach = false;
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            if (!displayHandle) {
                displayHandle = newHandle;
                attach = true;
            }
        }
        if (attach) {
            obs_display_add_draw_callback(newHandle, drawPreview, this);
            blog(LOG_INFO,
                 "[3D PinFX][EDITOR] attached native OBS draw callback display=%p source='%s' filter='%s'",
                 newHandle, obs_source_get_name(target), obs_source_get_name(foundFilter));
        }
    }

    obs_source_release(foundFilter);
    obs_source_release(target);
}

void PinFXPreviewOverlay::drawPreview(void *data, uint32_t cx, uint32_t cy)
{
    static_cast<PinFXPreviewOverlay *>(data)->drawHandles(cx, cy);
}

void PinFXPreviewOverlay::drawHandles(uint32_t cx, uint32_t cy)
{
    obs_source_t *filter = nullptr;
    obs_source_t *source = nullptr;
    bool enabled = false;
    {
        std::lock_guard<std::mutex> lock(stateMutex);
        enabled = editMode;
        if (filterSource)
            filter = obs_source_get_ref(filterSource);
        if (targetSource)
            source = obs_source_get_ref(targetSource);
    }
    if (!enabled || !filter || !source || !cx || !cy) {
        if (source)
            obs_source_release(source);
        if (filter)
            obs_source_release(filter);
        return;
    }

    const uint32_t sourceW = obs_source_get_width(source);
    const uint32_t sourceH = obs_source_get_height(source);
    if (!sourceW || !sourceH) {
        obs_source_release(source);
        obs_source_release(filter);
        return;
    }

    const Corners corners = readCorners(filter);
    obs_data_t *settings = obs_source_get_settings(filter);
    const double zoom = std::clamp(obs_data_get_double(settings, "zoom"), 0.1, 1.0);
    obs_data_release(settings);
    const Rect r = fittedImageRect(sourceW, sourceH, cx, cy);
    Vec2 points[4];
    for (int i = 0; i < 4; ++i) {
        points[i] = {r.x + zoomCoordinate(corners[i].x, zoom) * r.w,
                     r.y + zoomCoordinate(corners[i].y, zoom) * r.h};
    }

    gs_viewport_push();
    gs_projection_push();
    gs_matrix_push();
    gs_set_viewport(0, 0, (int)cx, (int)cy);
    gs_ortho(0.0f, (float)cx, 0.0f, (float)cy, -100.0f, 100.0f);

    gs_blend_state_push();
    gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);

    gs_effect_t *effect = obs_get_base_effect(OBS_EFFECT_SOLID);
    gs_eparam_t *colorParam = effect
        ? gs_effect_get_param_by_name(effect, "color") : nullptr;
    if (effect && colorParam) {
        struct vec4 color;
        vec4_set(&color, 1.0f, 0.80f, 0.10f, 1.0f);
        drawSolid(effect, colorParam, color, [&] {
            for (int i = 0; i < 4; ++i)
                lineQuad(points[i], points[(i + 1) % 4], 2.5);
        });

        vec4_set(&color, 0.08f, 0.08f, 0.08f, 1.0f);
        drawSolid(effect, colorParam, color, [&] {
            for (const Vec2 &p : points)
                circle(p, 7.5);
        });

        vec4_set(&color, 1.0f, 0.80f, 0.10f, 1.0f);
        drawSolid(effect, colorParam, color, [&] {
            for (const Vec2 &p : points)
                circle(p, 5.5);
        });
    }

    gs_blend_state_pop();
    gs_matrix_pop();
    gs_projection_pop();
    gs_viewport_pop();

    obs_source_release(source);
    obs_source_release(filter);
}

bool PinFXPreviewOverlay::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == displayWindow && event->type() == QEvent::PlatformSurface) {
        auto *surfaceEvent = static_cast<QPlatformSurfaceEvent *>(event);
        if (surfaceEvent->surfaceEventType() ==
            QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed) {
            // Remove our callback before OBS destroys the native display and its callback list.
            detachDrawCallback();
            return false;
        }
    }

    if (watched != displayWidget)
        return QObject::eventFilter(watched, event);

    {
        std::lock_guard<std::mutex> lock(stateMutex);
        if (!editMode)
            return QObject::eventFilter(watched, event);
    }

    if (event->type() == QEvent::MouseButtonPress) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() != Qt::LeftButton)
            return false;

        obs_source_t *filter = nullptr;
        obs_source_t *source = nullptr;
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            if (filterSource)
                filter = obs_source_get_ref(filterSource);
            if (targetSource)
                source = obs_source_get_ref(targetSource);
        }
        if (!filter || !source) {
            if (filter)
                obs_source_release(filter);
            if (source)
                obs_source_release(source);
            return false;
        }

        const double dpr = displayWidget->devicePixelRatioF();
        const double px = mouse->position().x() * dpr;
        const double py = mouse->position().y() * dpr;
        const uint32_t dw = (uint32_t)std::max(1.0, displayWidget->width() * dpr);
        const uint32_t dh = (uint32_t)std::max(1.0, displayWidget->height() * dpr);
        const Rect r = fittedImageRect(obs_source_get_width(source),
                                       obs_source_get_height(source), dw, dh);
        const Corners corners = readCorners(filter);
        obs_data_t *settings = obs_source_get_settings(filter);
        const double zoom = std::clamp(obs_data_get_double(settings, "zoom"), 0.1, 1.0);
        obs_data_release(settings);

        double best = 17.0 * dpr * 17.0 * dpr;
        int hit = -1;
        for (int i = 0; i < 4; ++i) {
            const double x = r.x + zoomCoordinate(corners[i].x, zoom) * r.w;
            const double y = r.y + zoomCoordinate(corners[i].y, zoom) * r.h;
            const double dx = x - px;
            const double dy = y - py;
            const double distance = dx * dx + dy * dy;
            if (distance < best) {
                best = distance;
                hit = i;
            }
        }

        obs_source_release(source);
        obs_source_release(filter);

        if (hit >= 0) {
            draggingCorner = hit;
            displayWidget->grabMouse();
            mouse->accept();
            return true;
        }
        return false;
    }

    if (event->type() == QEvent::MouseMove && draggingCorner >= 0) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        obs_source_t *filter = nullptr;
        obs_source_t *source = nullptr;
        {
            std::lock_guard<std::mutex> lock(stateMutex);
            if (filterSource)
                filter = obs_source_get_ref(filterSource);
            if (targetSource)
                source = obs_source_get_ref(targetSource);
        }
        if (!filter || !source) {
            if (filter)
                obs_source_release(filter);
            if (source)
                obs_source_release(source);
            return true;
        }

        const double dpr = displayWidget->devicePixelRatioF();
        const uint32_t dw = (uint32_t)std::max(1.0, displayWidget->width() * dpr);
        const uint32_t dh = (uint32_t)std::max(1.0, displayWidget->height() * dpr);
        const Rect r = fittedImageRect(obs_source_get_width(source),
                                       obs_source_get_height(source), dw, dh);
        obs_data_t *settings = obs_source_get_settings(filter);
        const double zoom = std::clamp(obs_data_get_double(settings, "zoom"), 0.1, 1.0);
        obs_data_release(settings);
        if (r.w > 0.0 && r.h > 0.0) {
            Corners corners = readCorners(filter);
            corners[draggingCorner].x = std::clamp(
                unzoomCoordinate((mouse->position().x() * dpr - r.x) / r.w, zoom),
                0.0, 1.0);
            corners[draggingCorner].y = std::clamp(
                unzoomCoordinate((mouse->position().y() * dpr - r.y) / r.h, zoom),
                0.0, 1.0);
            writeCorners(filter, corners);
            if (displayWidget)
                displayWidget->update();
        }
        obs_source_release(source);
        obs_source_release(filter);
        mouse->accept();
        return true;
    }

    if (event->type() == QEvent::MouseButtonRelease && draggingCorner >= 0) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton) {
            draggingCorner = -1;
            if (displayWidget)
                displayWidget->releaseMouse();
            mouse->accept();
            return true;
        }
    }

    return QObject::eventFilter(watched, event);
}
