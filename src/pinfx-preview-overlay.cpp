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


double cross(const Corner &a, const Corner &b, const Corner &c)
{
    return (b.x-a.x)*(c.y-b.y) - (b.y-a.y)*(c.x-b.x);
}

// A valid pin remains a convex quad with its original winding. The small
// positive margin permits an almost-collapsed triangle, but never a flip.
bool isValidQuad(const Corners &q)
{
    constexpr double minCross = 1.0e-5;
    double signedArea = 0.0;
    for (int i=0;i<4;++i) {
        const Corner &a=q[i], &b=q[(i+1)%4], &c=q[(i+2)%4];
        const double turn=cross(a,b,c);
        if (!std::isfinite(turn) || turn <= minCross)
            return false;
        signedArea += a.x*b.y-b.x*a.y;
    }
    return std::isfinite(signedArea) && signedArea > minCross*4.0;
}

Corners constrainCornerMove(const Corners &from, const Corners &candidate,
                            int movedCorner)
{
    if (isValidQuad(candidate))
        return candidate;

    // Find the furthest valid point along this drag segment. This keeps the
    // motion continuous and stops precisely before the quad becomes concave,
    // self-intersecting, degenerate, or changes orientation.
    double low=0.0, high=1.0;
    Corners best=from;
    for (int iteration=0; iteration<28; ++iteration) {
        const double t=(low+high)*0.5;
        Corners test=from;
        test[movedCorner].x=from[movedCorner].x+
            (candidate[movedCorner].x-from[movedCorner].x)*t;
        test[movedCorner].y=from[movedCorner].y+
            (candidate[movedCorner].y-from[movedCorner].y)*t;
        if (isValidQuad(test)) {
            low=t;
            best=test;
        } else {
            high=t;
        }
    }
    return best;
}

struct Rect { double x, y, w, h; };

struct Point { double x, y; };

bool solveHomographyFromPoints(const Point src[4], const Point dst[4], double h[8])
{
    double a[8][9]{};
    for (int i=0;i<4;++i) {
        const double u=src[i].x, v=src[i].y, x=dst[i].x, y=dst[i].y;
        const int r=i*2;
        a[r][0]=u; a[r][1]=v; a[r][2]=1; a[r][6]=-u*x; a[r][7]=-v*x; a[r][8]=x;
        a[r+1][3]=u; a[r+1][4]=v; a[r+1][5]=1; a[r+1][6]=-u*y; a[r+1][7]=-v*y; a[r+1][8]=y;
    }
    for (int col=0;col<8;++col) {
        int pivot=col;
        for (int row=col+1;row<8;++row)
            if (std::abs(a[row][col])>std::abs(a[pivot][col])) pivot=row;
        if (std::abs(a[pivot][col])<1e-10) return false;
        if (pivot!=col) for (int j=col;j<9;++j) std::swap(a[pivot][j],a[col][j]);
        const double div=a[col][col];
        for (int j=col;j<9;++j) a[col][j]/=div;
        for (int row=0;row<8;++row) if(row!=col) {
            const double f=a[row][col];
            for(int j=col;j<9;++j) a[row][j]-=f*a[col][j];
        }
    }
    for(int i=0;i<8;++i) h[i]=a[i][8];
    return true;
}

bool solveHomography(const Corners &q, double h[8])
{
    const Point src[4]={{0,0},{1,0},{1,1},{0,1}};
    Point dst[4];
    for(int i=0;i<4;++i) dst[i]={q[i].x,q[i].y};
    return solveHomographyFromPoints(src,dst,h);
}
Point mapPoint(const double h[8], double u, double v)
{
    const double d=h[6]*u+h[7]*v+1.0;
    return {(h[0]*u+h[1]*v+h[2])/d,(h[3]*u+h[4]*v+h[5])/d};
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

static const char *kOverlayDownsampleEffect = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float2 texel_size;
sampler_state point_sampler {
    Filter = Point;
    AddressU = Clamp;
    AddressV = Clamp;
};
struct VertInOut {
    float4 pos : POSITION;
    float2 uv : TEXCOORD0;
};
VertInOut VSDownsample(VertInOut v) {
    VertInOut o;
    o.pos = mul(float4(v.pos.xyz, 1.0), ViewProj);
    o.uv = v.uv;
    return o;
}
float4 PSDownsample(VertInOut v) : TARGET {
    float2 d = texel_size;
    float4 c = 0.0;
    c += image.Sample(point_sampler, v.uv + d * float2(-1.5, -1.5));
    c += image.Sample(point_sampler, v.uv + d * float2(-0.5, -1.5));
    c += image.Sample(point_sampler, v.uv + d * float2( 0.5, -1.5));
    c += image.Sample(point_sampler, v.uv + d * float2( 1.5, -1.5));
    c += image.Sample(point_sampler, v.uv + d * float2(-1.5, -0.5));
    c += image.Sample(point_sampler, v.uv + d * float2(-0.5, -0.5));
    c += image.Sample(point_sampler, v.uv + d * float2( 0.5, -0.5));
    c += image.Sample(point_sampler, v.uv + d * float2( 1.5, -0.5));
    c += image.Sample(point_sampler, v.uv + d * float2(-1.5,  0.5));
    c += image.Sample(point_sampler, v.uv + d * float2(-0.5,  0.5));
    c += image.Sample(point_sampler, v.uv + d * float2( 0.5,  0.5));
    c += image.Sample(point_sampler, v.uv + d * float2( 1.5,  0.5));
    c += image.Sample(point_sampler, v.uv + d * float2(-1.5,  1.5));
    c += image.Sample(point_sampler, v.uv + d * float2(-0.5,  1.5));
    c += image.Sample(point_sampler, v.uv + d * float2( 0.5,  1.5));
    c += image.Sample(point_sampler, v.uv + d * float2( 1.5,  1.5));
    return c * (1.0 / 16.0);
}
technique Downsample {
    pass {
        vertex_shader = VSDownsample(v);
        pixel_shader = PSDownsample(v);
    }
}
)";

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
    if (overlayRender || overlayDownsampleEffect) {
        obs_enter_graphics();
        if (overlayRender) {
            gs_texrender_destroy(overlayRender);
            overlayRender = nullptr;
        }
        if (overlayDownsampleEffect) {
            gs_effect_destroy(overlayDownsampleEffect);
            overlayDownsampleEffect = nullptr;
        }
        obs_leave_graphics();
    }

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

    const uint32_t sourceW = obs_source_get_base_width(source);
    const uint32_t sourceH = obs_source_get_base_height(source);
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
    double homography[8];
    if (!solveHomography(corners, homography)) {
        obs_source_release(source);
        obs_source_release(filter);
        return;
    }
    const double inset = (1.0 - zoom) * 0.5;
    const Point imageCorners[4] = {
        mapPoint(homography, inset, inset),
        mapPoint(homography, 1.0-inset, inset),
        mapPoint(homography, 1.0-inset, 1.0-inset),
        mapPoint(homography, inset, 1.0-inset)
    };
    Vec2 points[4];
    for (int i=0;i<4;++i)
        points[i] = {r.x + imageCorners[i].x*r.w, r.y + imageCorners[i].y*r.h};

    // Render only the guides at 4x resolution and downsample them. This
    // antialiases strokes and circular handles without touching the image.
    constexpr uint32_t aaScale=4;
    const uint32_t aaW=cx*aaScale, aaH=cy*aaScale;
    if (!overlayRender)
        overlayRender=gs_texrender_create(GS_RGBA,GS_ZS_NONE);
    else
        gs_texrender_reset(overlayRender);

    if (overlayRender && gs_texrender_begin(overlayRender,aaW,aaH)) {
        gs_viewport_push();
        gs_projection_push();
        gs_matrix_push();
        gs_set_viewport(0,0,(int)aaW,(int)aaH);
        gs_ortho(0.0f,(float)aaW,0.0f,(float)aaH,-100.0f,100.0f);
        struct vec4 clearColor;
        vec4_zero(&clearColor);
        gs_clear(GS_CLEAR_COLOR,&clearColor,0.0f,0);

        gs_blend_state_push();
        gs_blend_function(GS_BLEND_SRCALPHA,GS_BLEND_INVSRCALPHA);
        gs_effect_t *solid=obs_get_base_effect(OBS_EFFECT_SOLID);
        gs_eparam_t *colorParam=solid
            ? gs_effect_get_param_by_name(solid,"color") : nullptr;
        if (solid && colorParam) {
            struct vec4 color;
            vec4_set(&color,1.0f,0.80f,0.10f,1.0f);
            drawSolid(solid,colorParam,color,[&] {
                for (int i=0;i<4;++i) {
                    const Vec2 a{points[i].x*aaScale,points[i].y*aaScale};
                    const Vec2 b{points[(i+1)%4].x*aaScale,
                                 points[(i+1)%4].y*aaScale};
                    lineQuad(a,b,1.0*aaScale);
                }
            });
            vec4_set(&color,0.08f,0.08f,0.08f,1.0f);
            drawSolid(solid,colorParam,color,[&] {
                for (const Vec2 &p:points)
                    circle({p.x*aaScale,p.y*aaScale},7.5*aaScale);
            });
            vec4_set(&color,1.0f,0.80f,0.10f,1.0f);
            drawSolid(solid,colorParam,color,[&] {
                for (const Vec2 &p:points)
                    circle({p.x*aaScale,p.y*aaScale},5.5*aaScale);
            });
        }
        gs_blend_state_pop();
        gs_matrix_pop();
        gs_projection_pop();
        gs_viewport_pop();
        gs_texrender_end(overlayRender);

        gs_texture_t *overlayTexture=gs_texrender_get_texture(overlayRender);
        if (!overlayDownsampleEffect) {
            char *errors = nullptr;
            overlayDownsampleEffect = gs_effect_create(
                kOverlayDownsampleEffect, "3D PinFX overlay downsample", &errors);
            if (errors) {
                blog(LOG_ERROR, "[3D PinFX][EDITOR] downsample shader: %s", errors);
                bfree(errors);
            }
        }
        gs_effect_t *effect=overlayDownsampleEffect;
        gs_eparam_t *imageParam=effect
            ? gs_effect_get_param_by_name(effect,"image") : nullptr;
        gs_eparam_t *texelParam=effect
            ? gs_effect_get_param_by_name(effect,"texel_size") : nullptr;
        if (overlayTexture && effect && imageParam && texelParam) {
            gs_effect_set_texture(imageParam,overlayTexture);
            vec2 texelSize;
            vec2_set(&texelSize,1.0f/(float)aaW,1.0f/(float)aaH);
            gs_effect_set_vec2(texelParam,&texelSize);
            gs_blend_state_push();
            gs_blend_function(GS_BLEND_SRCALPHA,GS_BLEND_INVSRCALPHA);
            while (gs_effect_loop(effect,"Downsample"))
                gs_draw_sprite(overlayTexture,0,cx,cy);
            gs_blend_state_pop();
        }
    }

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
        const Rect r = fittedImageRect(obs_source_get_base_width(source),
                                       obs_source_get_base_height(source), dw, dh);
        const Corners corners = readCorners(filter);
        obs_data_t *settings = obs_source_get_settings(filter);
        const double zoom = std::clamp(obs_data_get_double(settings, "zoom"), 0.1, 1.0);
        obs_data_release(settings);

        double homography[8];
        if (!solveHomography(corners, homography)) {
            obs_source_release(source);
            obs_source_release(filter);
            return false;
        }
        const double inset = (1.0 - zoom) * 0.5;
        const Point imageCorners[4] = {
            mapPoint(homography,inset,inset),
            mapPoint(homography,1.0-inset,inset),
            mapPoint(homography,1.0-inset,1.0-inset),
            mapPoint(homography,inset,1.0-inset)
        };
        double best = 17.0*dpr*17.0*dpr;
        int hit = -1;
        for(int i=0;i<4;++i) {
            const double x=r.x+imageCorners[i].x*r.w, y=r.y+imageCorners[i].y*r.h;
            const double dx=x-px, dy=y-py, distance=dx*dx+dy*dy;
            if(distance<best){best=distance;hit=i;}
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
        const Rect r = fittedImageRect(obs_source_get_base_width(source),
                                       obs_source_get_base_height(source), dw, dh);
        obs_data_t *settings = obs_source_get_settings(filter);
        const double zoom = std::clamp(obs_data_get_double(settings, "zoom"), 0.1, 1.0);
        obs_data_release(settings);
        if (r.w > 0.0 && r.h > 0.0) {
            Corners corners = readCorners(filter);
            const double targetX = std::clamp((mouse->position().x()*dpr-r.x)/r.w,0.0,1.0);
            const double targetY = std::clamp((mouse->position().y()*dpr-r.y)/r.h,0.0,1.0);
            const double inset=(1.0-zoom)*0.5;
            const Point inner[4]={
                {inset,inset},{1.0-inset,inset},
                {1.0-inset,1.0-inset},{inset,1.0-inset}
            };
            const Point unit[4]={{0,0},{1,0},{1,1},{0,1}};
            double currentHomography[8];
            if (solveHomography(corners,currentHomography)) {
                // Drag in visible-handle space. The three untouched handles
                // remain exactly where they are, including at reduced zoom.
                Corners visible{}, candidate{};
                for (int i=0;i<4;++i) {
                    const Point p=mapPoint(currentHomography,inner[i].x,inner[i].y);
                    visible[i]={p.x,p.y};
                }
                candidate=visible;
                candidate[draggingCorner]={targetX,targetY};

                // Stop at the first degenerate/inverted triangle. The
                // constraint interpolates only the dragged corner; it never
                // adjusts any of the other three corners.
                const Corners limited=constrainCornerMove(
                    visible,candidate,draggingCorner);

                Point src[4],dst[4];
                for (int i=0;i<4;++i) {
                    src[i]=inner[i];
                    dst[i]={limited[i].x,limited[i].y};
                }

                double adjusted[8];
                if (solveHomographyFromPoints(src,dst,adjusted)) {
                    Corners updated=corners;
                    for (int i=0;i<4;++i) {
                        const Point p=mapPoint(adjusted,unit[i].x,unit[i].y);
                        updated[i]={p.x,p.y};
                    }
                    writeCorners(filter,updated);
                }
            }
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
