#include "pinfx-preview-overlay.hpp"

#include <obs-module.h>
#include <obs.h>
#include <obs-frontend-api.h>
#include <qt-display.hpp>
#include <graphics/matrix4.h>
#include <graphics/vec3.h>
#include <obs-source.h>

#include <QApplication>
#include <QCursor>
#include <QMouseEvent>
#include <QPushButton>
#include <QPlatformSurfaceEvent>
#include <QWindow>

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <cstring>
#include <mutex>

namespace {
constexpr int kPollIntervalMs = 150;
constexpr const char *kFilterId = "3d_pinfx_filter";
constexpr const char *kFilterName = "3D PinFX";

constexpr const char *kGuideSourceId = "3d_pinfx_helper_canvas";
struct GuideCanvas { uint32_t width = 1, height = 1; };
void *guideCanvasCreate(obs_data_t *settings, obs_source_t *)
{
    auto *canvas = new GuideCanvas;
    canvas->width = (uint32_t)std::clamp<int64_t>(obs_data_get_int(settings, "width"), int64_t{1}, int64_t{32768});
    canvas->height = (uint32_t)std::clamp<int64_t>(obs_data_get_int(settings, "height"), int64_t{1}, int64_t{32768});
    return canvas;
}
void guideCanvasDestroy(void *data) { delete static_cast<GuideCanvas *>(data); }
uint32_t guideCanvasWidth(void *data) { return static_cast<GuideCanvas *>(data)->width; }
uint32_t guideCanvasHeight(void *data) { return static_cast<GuideCanvas *>(data)->height; }
void guideCanvasRender(void *, gs_effect_t *) {}

struct GuideItemSearch { obs_source_t *source; obs_sceneitem_t *item = nullptr; };
bool findGuideItemCallback(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
    auto *search = static_cast<GuideItemSearch *>(param);
    if (obs_sceneitem_get_source(item) == search->source) {
        search->item = item;
        return false;
    }
    return true;
}
obs_sceneitem_t *findGuideItem(obs_scene_t *scene, obs_source_t *source)
{
    GuideItemSearch search{source, nullptr};
    if (scene && source)
        obs_scene_enum_items(scene, findGuideItemCallback, &search);
    return search.item;
}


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

bool coordinateWithinOrMovingInward(double from, double to,
                                     double minimum, double maximum)
{
    // A handle can already be beyond the soft margin because of perspective
    // mapping or a previously valid transform. Do not trap it there: allow
    // movement back toward the canvas, while forbidding movement farther out.
    if (from < minimum)
        return to >= from && to <= maximum;
    if (from > maximum)
        return to <= from && to >= minimum;
    return to >= minimum && to <= maximum;
}

bool pointWithinOrMovingInward(const Corner &from, const Corner &to,
                               double marginX, double marginY)
{
    return coordinateWithinOrMovingInward(from.x, to.x, marginX, 1.0-marginX) &&
           coordinateWithinOrMovingInward(from.y, to.y, marginY, 1.0-marginY);
}

Corners constrainCornerMove(const Corners &from, const Corners &candidate,
                            int movedCorner, double marginX, double marginY,
                            bool allowOutside)
{
    // Only the actively dragged handle is constrained. If it starts outside
    // the soft margin, inward movement remains possible.
    auto acceptable = [&](const Corners &q) {
        return isValidQuad(q) &&
               (allowOutside ||
                pointWithinOrMovingInward(from[movedCorner], q[movedCorner],
                                          marginX, marginY));
    };
    if (acceptable(candidate))
        return candidate;

    double low=0.0, high=1.0;
    Corners best=from;
    for (int iteration=0; iteration<28; ++iteration) {
        const double t=(low+high)*0.5;
        Corners test=from;
        test[movedCorner].x=from[movedCorner].x+
            (candidate[movedCorner].x-from[movedCorner].x)*t;
        test[movedCorner].y=from[movedCorner].y+
            (candidate[movedCorner].y-from[movedCorner].y)*t;
        if (acceptable(test)) {
            low=t;
            best=test;
        } else {
            high=t;
        }
    }
    return best;
}

Corners constrainEdgeMove(const Corners &from, const Corners &candidate,
                          int edge, double marginX, double marginY,
                          bool allowOutside)
{
    const int next=(edge+1)%4;
    // Only the two endpoints of the dragged edge are constrained. An
    // endpoint already beyond the soft margin may always move back inward.
    // Edge handles move along the edge's normal. For top/bottom edges
    // the constrained canvas axis is Y; for left/right edges it is X.
    // Checking the tangential coordinate as well can reject a valid inward
    // move on a slanted perspective edge (one endpoint drifts tangentially).
    auto endpointWithin = [&](int index, const Corners &q) {
        // Test both canvas axes, not only the edge's nominal normal axis.
        // Shift moves parallel to a slanted edge and therefore changes both
        // coordinates. Each coordinate may move inward from an existing
        // limit, but may not move farther out through the opposite limit.
        return pointWithinOrMovingInward(from[index], q[index],
                                         marginX, marginY);
    };
    auto acceptable = [&](const Corners &q) {
        return isValidQuad(q) &&
               (allowOutside ||
                (endpointWithin(edge, q) && endpointWithin(next, q)));
    };
    if (acceptable(candidate))
        return candidate;

    double low=0.0, high=1.0;
    Corners best=from;
    for (int iteration=0; iteration<28; ++iteration) {
        const double t=(low+high)*0.5;
        Corners test=from;
        for (const int index : {edge,next}) {
            test[index].x=from[index].x+
                (candidate[index].x-from[index].x)*t;
            test[index].y=from[index].y+
                (candidate[index].y-from[index].y)*t;
        }
        if (acceptable(test)) {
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

// Emit a constant-alpha strip on one side of a line. Each alpha band is
// rendered in its own Solid pass, so no per-vertex color array is needed.
bool pointInQuad(const Vec2 &p, const Vec2 q[4])
{
    bool inside = false;
    for (int i = 0, j = 3; i < 4; j = i++) {
        const bool crosses = ((q[i].y > p.y) != (q[j].y > p.y)) &&
            (p.x < (q[j].x - q[i].x) * (p.y - q[i].y) /
                       (q[j].y - q[i].y) + q[i].x);
        if (crosses)
            inside = !inside;
    }
    return inside;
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

void square(const Vec2 &center, double halfSize)
{
    const Vec2 tl{center.x-halfSize, center.y-halfSize};
    const Vec2 tr{center.x+halfSize, center.y-halfSize};
    const Vec2 br{center.x+halfSize, center.y+halfSize};
    const Vec2 bl{center.x-halfSize, center.y+halfSize};
    triangle(tl,tr,br);
    triangle(tl,br,bl);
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

void PinFXPreviewOverlay::registerGuideSource()
{
    static obs_source_info info{};
    info.id = kGuideSourceId;
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_VIDEO;
    info.get_name = [](void *) { return "3D PinFX Helper Canvas"; };
    info.create = guideCanvasCreate;
    info.destroy = guideCanvasDestroy;
    info.get_width = guideCanvasWidth;
    info.get_height = guideCanvasHeight;
    info.video_render = guideCanvasRender;
    obs_register_source(&info);
}

void PinFXPreviewOverlay::removeGuideObject()
{
    if (guideSource && guideScene) {
        if (obs_sceneitem_t *item = findGuideItem(guideScene, guideSource))
            obs_sceneitem_remove(item);
    }
    if (guideScene) {
        obs_scene_release(guideScene);
        guideScene = nullptr;
    }
    if (guideSource) {
        obs_source_release(guideSource);
        guideSource = nullptr;
    }
}

void PinFXPreviewOverlay::updateGuideObject(obs_source_t *target, obs_source_t *filter)
{
    obs_data_t *settings = filter ? obs_source_get_settings(filter) : nullptr;
    const bool show = settings && obs_data_get_bool(settings, "show_guides");
    if (settings)
        obs_data_release(settings);
    if (!show || !target || !filter) {
        removeGuideObject();
        return;
    }

    obs_source_t *sceneSource = obs_frontend_get_current_scene();
    obs_scene_t *scene = sceneSource ? obs_scene_from_source(sceneSource) : nullptr;
    obs_sceneitem_t *targetItem = findGuideItem(scene, target);
    if (!scene || !targetItem) {
        if (sceneSource) obs_source_release(sceneSource);
        removeGuideObject();
        return;
    }

    const uint32_t sourceW = std::max(1u, obs_source_get_base_width(target));
    const uint32_t sourceH = std::max(1u, obs_source_get_base_height(target));
    const uint32_t helperW = std::min(32768u, sourceW * 7u);
    const uint32_t helperH = std::min(32768u, sourceH * 7u);

    // Recreate if the active scene changed or the helper dimensions changed.
    if (guideScene != scene || !guideSource ||
        obs_source_get_width(guideSource) != helperW ||
        obs_source_get_height(guideSource) != helperH) {
        removeGuideObject();
        obs_data_t *sourceSettings = obs_data_create();
        obs_data_set_int(sourceSettings, "width", helperW);
        obs_data_set_int(sourceSettings, "height", helperH);
        guideSource = obs_source_create_private(kGuideSourceId,
                                                 "3D PinFX Helper Canvas",
                                                 sourceSettings);
        obs_data_release(sourceSettings);
        if (!guideSource) {
            obs_source_release(sceneSource);
            return;
        }
        guideScene = scene;
        obs_scene_addref(guideScene);
        obs_sceneitem_t *created = obs_scene_add(scene, guideSource);
        if (!created) {
            removeGuideObject();
            obs_source_release(sceneSource);
            return;
        }
    }

    obs_sceneitem_t *helperItem = findGuideItem(scene, guideSource);
    if (helperItem) {
        matrix4 boxTransform;
        obs_sceneitem_get_box_transform(targetItem, &boxTransform);
        vec3 localCenter, sceneCenter;
        vec3_set(&localCenter, 0.5f, 0.5f, 0.0f);
        vec3_transform(&sceneCenter, &localCenter, &boxTransform);

        obs_transform_info targetInfo{};
        obs_sceneitem_get_info(targetItem, &targetInfo);
        obs_transform_info helperInfo{};
        helperInfo.pos.x = sceneCenter.x;
        helperInfo.pos.y = sceneCenter.y;
        helperInfo.rot = targetInfo.rot;
        helperInfo.scale = targetInfo.scale;
        helperInfo.alignment = OBS_ALIGN_CENTER;
        helperInfo.bounds_type = OBS_BOUNDS_NONE;
        obs_sceneitem_set_info(helperItem, &helperInfo);

        // Scene order position zero is the topmost item. Place the helper
        // immediately below the edited source, so its future guides show
        // outside the source while the source itself covers the interior.
        const int targetOrder = obs_sceneitem_get_order_position(targetItem);
        obs_sceneitem_set_order_position(helperItem, targetOrder + 1);
    }
    obs_source_release(sceneSource);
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
    if (window) {
        // OBS creates property buttons as QPushButtons with QSizePolicy::Maximum.
        // Give these two controls an explicit, identical width instead of
        // trying to equalize their widths by padding their text.
        constexpr int mirrorButtonWidth = 120; // Qt logical pixels
        const auto buttons = window->findChildren<QPushButton *>();
        for (QPushButton *button : buttons) {
            const QString text = button->text().trimmed();
            if (text == QStringLiteral("Flip Vertical") ||
                text == QStringLiteral("Flip Horizontal")) {
                if (button->width() != mirrorButtonWidth ||
                    button->minimumWidth() != mirrorButtonWidth ||
                    button->maximumWidth() != mirrorButtonWidth)
                    button->setFixedWidth(mirrorButtonWidth);
            }
        }
    }
    if (!window) {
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
        if (displayWidget) {
            displayWidget->setMouseTracking(true);
            displayWidget->setAttribute(Qt::WA_Hover, true);
            displayWidget->installEventFilter(this);
        }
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

namespace {
bool shouldLogShiftDrag()
{
    using clock = std::chrono::steady_clock;
    static clock::time_point last{};
    const auto now = clock::now();
    if (now - last < std::chrono::milliseconds(200))
        return false;
    last = now;
    return true;
}

struct GuideFindData { obs_source_t *target; obs_sceneitem_t *item = nullptr; };
bool findGuideItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
    auto *find=static_cast<GuideFindData *>(param);
    if(obs_sceneitem_get_source(item)==find->target) { find->item=item; return false; }
    return true;
}
bool clipGuideLine(const Vec2 &a,const Vec2 &b,double width,double height,Vec2 &outA,Vec2 &outB)
{
    const double dx=b.x-a.x,dy=b.y-a.y;
    double t0=-1.0e30,t1=1.0e30;
    auto clip=[&](double p,double q) {
        if(std::abs(p)<1.0e-12) return q>=0.0;
        const double t=q/p;
        if(p<0.0) t0=std::max(t0,t); else t1=std::min(t1,t);
        return t0<=t1;
    };
    if(!clip(-dx,a.x)||!clip(dx,width-a.x)||!clip(-dy,a.y)||!clip(dy,height-a.y)) return false;
    outA={a.x+t0*dx,a.y+t0*dy}; outB={a.x+t1*dx,a.y+t1*dy}; return true;
}
}

// Render only the yellow connector strokes at 4x resolution, then explicitly
// linearly downsample them into the OBS preview. No outline or dark fringe.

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
        points[i] = {r.x + imageCorners[i].x*r.w,
                     r.y + imageCorners[i].y*r.h};

    gs_viewport_push();
    gs_projection_push();
    gs_matrix_push();
    gs_set_viewport(0, 0, (int)cx, (int)cy);
    gs_ortho(0.0f, (float)cx, 0.0f, (float)cy, -100.0f, 100.0f);

    gs_blend_state_push();
    gs_blend_function(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA);
    gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
    gs_eparam_t *colorParam = solid
        ? gs_effect_get_param_by_name(solid, "color") : nullptr;
    if (solid && colorParam) {
        struct vec4 color;


        // Handles are deliberately drawn after the connecting lines.
        vec4_set(&color, 0.08f, 0.08f, 0.08f, 1.0f);
        drawSolid(solid, colorParam, color, [&] {
            for (const Vec2 &p : points)
                circle(p, 7.5);
        });

        vec4_set(&color, 1.0f, 0.80f, 0.10f, 1.0f);
        drawSolid(solid, colorParam, color, [&] {
            for (const Vec2 &p : points)
                circle(p, 5.5);
        });

        const Vec2 edgeMidpoints[4] = {
            {(points[0].x+points[1].x)*0.5, (points[0].y+points[1].y)*0.5},
            {(points[1].x+points[2].x)*0.5, (points[1].y+points[2].y)*0.5},
            {(points[2].x+points[3].x)*0.5, (points[2].y+points[3].y)*0.5},
            {(points[3].x+points[0].x)*0.5, (points[3].y+points[0].y)*0.5}
        };
        vec4_set(&color, 0.08f, 0.08f, 0.08f, 1.0f);
        drawSolid(solid, colorParam, color, [&] {
            for (const Vec2 &p : edgeMidpoints)
                square(p, 6.5);
        });
        vec4_set(&color, 1.0f, 0.80f, 0.10f, 1.0f);
        drawSolid(solid, colorParam, color, [&] {
            for (const Vec2 &p : edgeMidpoints)
                square(p, 4.5);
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
        Vec2 visibleCorners[4];
        double best = 17.0*dpr*17.0*dpr;
        int hit = -1;
        for(int i=0;i<4;++i) {
            const double x=r.x+imageCorners[i].x*r.w;
            const double y=r.y+imageCorners[i].y*r.h;
            visibleCorners[i]={x,y};
            const double dx=x-px, dy=y-py, distance=dx*dx+dy*dy;
            if(distance<best){best=distance;hit=i;}
        }

        if (hit >= 0) {
            draggingCorner = hit;
            draggingEdge = -1;
            draggingWhole = false;
            displayWidget->grabMouse();
            obs_source_release(source);
            obs_source_release(filter);
            mouse->accept();
            return true;
        }

        int edgeHit = -1;
        best = 12.0*dpr*12.0*dpr;
        for (int i=0;i<4;++i) {
            const Vec2 midpoint{
                (visibleCorners[i].x+visibleCorners[(i+1)%4].x)*0.5,
                (visibleCorners[i].y+visibleCorners[(i+1)%4].y)*0.5
            };
            const double dx=midpoint.x-px, dy=midpoint.y-py;
            const double distance=dx*dx+dy*dy;
            if (distance<best) {
                best=distance;
                edgeHit=i;
            }
        }
        if (edgeHit >= 0) {
            draggingCorner = -1;
            draggingEdge = edgeHit;
            draggingWhole = false;
            dragStartCorners = {{corners[0].x, corners[0].y,
                                 corners[1].x, corners[1].y,
                                 corners[2].x, corners[2].y,
                                 corners[3].x, corners[3].y}};
            dragStartX = (px-r.x)/r.w;
            dragStartY = (py-r.y)/r.h;
            displayWidget->grabMouse();
            obs_source_release(source);
            obs_source_release(filter);
            mouse->accept();
            return true;
        }

        if (pointInQuad({px, py}, visibleCorners)) {
            draggingCorner = -1;
            draggingWhole = true;
            dragStartCorners = {{corners[0].x, corners[0].y,
                                 corners[1].x, corners[1].y,
                                 corners[2].x, corners[2].y,
                                 corners[3].x, corners[3].y}};
            dragStartX = (px - r.x) / r.w;
            dragStartY = (py - r.y) / r.h;
            displayWidget->grabMouse();
            obs_source_release(source);
            obs_source_release(filter);
            mouse->accept();
            return true;
        }

        obs_source_release(source);
        obs_source_release(filter);
        return false;
    }

    if (event->type() == QEvent::MouseMove &&
        draggingCorner < 0 && draggingEdge < 0 && !draggingWhole) {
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
            displayWidget->unsetCursor();
            return QObject::eventFilter(watched, event);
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
        double h[8];
        if (!solveHomography(corners, h)) {
            displayWidget->unsetCursor();
        } else {
            const double inset = (1.0 - zoom) * 0.5;
            const Point uv[4] = {{inset,inset},{1.0-inset,inset},
                                 {1.0-inset,1.0-inset},{inset,1.0-inset}};
            Vec2 p[4];
            for (int i=0;i<4;++i) {
                const Point q=mapPoint(h,uv[i].x,uv[i].y);
                p[i]={r.x+q.x*r.w,r.y+q.y*r.h};
            }

            bool onCorner=false;
            for (const Vec2 &q : p) {
                const double dx=q.x-px, dy=q.y-py;
                if (dx*dx+dy*dy <= 17.0*dpr*17.0*dpr) {
                    onCorner=true;
                    break;
                }
            }

            int onEdge=-1;
            double best=12.0*dpr*12.0*dpr;
            for (int i=0;i<4;++i) {
                const Vec2 mid{(p[i].x+p[(i+1)%4].x)*0.5,
                               (p[i].y+p[(i+1)%4].y)*0.5};
                const double dx=mid.x-px, dy=mid.y-py;
                const double distance=dx*dx+dy*dy;
                if (distance<best) {
                    best=distance;
                    onEdge=i;
                }
            }

            if (onCorner) {
                displayWidget->setCursor(Qt::CrossCursor); // Precision Select
            } else if (onEdge>=0) {
                const Vec2 edge{p[(onEdge+1)%4].x-p[onEdge].x,
                                p[(onEdge+1)%4].y-p[onEdge].y};
                displayWidget->setCursor(std::abs(edge.x)>=std::abs(edge.y)
                    ? Qt::SizeVerCursor : Qt::SizeHorCursor);
            } else if (pointInQuad({px,py},p)) {
                displayWidget->setCursor(Qt::PointingHandCursor);
            } else {
                displayWidget->unsetCursor();
            }
        }
        obs_source_release(source);
        obs_source_release(filter);
        return QObject::eventFilter(watched, event);
    }

    if (event->type() == QEvent::MouseMove &&
        (draggingCorner >= 0 || draggingEdge >= 0 || draggingWhole)) {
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

        const bool shiftHeld =
            shiftHeld;
        const Qt::KeyboardModifiers eventModifiers = mouse->modifiers();
        const double dpr = displayWidget->devicePixelRatioF();
        const uint32_t dw = (uint32_t)std::max(1.0, displayWidget->width() * dpr);
        const uint32_t dh = (uint32_t)std::max(1.0, displayWidget->height() * dpr);
        const Rect r = fittedImageRect(obs_source_get_base_width(source),
                                       obs_source_get_base_height(source), dw, dh);
        obs_data_t *settings = obs_source_get_settings(filter);
        const double zoom = std::clamp(obs_data_get_double(settings, "zoom"), 0.1, 1.0);
        obs_data_release(settings);
        if (r.w > 0.0 && r.h > 0.0 && draggingWhole) {
            const double currentX = (mouse->position().x() * dpr - r.x) / r.w;
            const double currentY = (mouse->position().y() * dpr - r.y) / r.h;
            double dx = currentX - dragStartX;
            double dy = currentY - dragStartY;

            // Constrain the translated quad by its visible, zoomed bounds.
            // The stored corners describe the full source quad; at reduced
            // zoom the displayed image occupies only the inset homography.
            Corners startCorners{};
            for (int i = 0; i < 4; ++i) {
                startCorners[i] = {dragStartCorners[i * 2],
                                   dragStartCorners[i * 2 + 1]};
            }

            double minX = startCorners[0].x, maxX = startCorners[0].x;
            double minY = startCorners[0].y, maxY = startCorners[0].y;
            double startHomography[8];
            if (solveHomography(startCorners, startHomography)) {
                const double inset = (1.0 - zoom) * 0.5;
                const Point visible[4] = {
                    mapPoint(startHomography, inset, inset),
                    mapPoint(startHomography, 1.0 - inset, inset),
                    mapPoint(startHomography, 1.0 - inset, 1.0 - inset),
                    mapPoint(startHomography, inset, 1.0 - inset)
                };
                minX = maxX = visible[0].x;
                minY = maxY = visible[0].y;
                for (int i = 1; i < 4; ++i) {
                    minX = std::min(minX, visible[i].x);
                    maxX = std::max(maxX, visible[i].x);
                    minY = std::min(minY, visible[i].y);
                    maxY = std::max(maxY, visible[i].y);
                }
            } else {
                for (int i = 1; i < 4; ++i) {
                    minX = std::min(minX, startCorners[i].x);
                    maxX = std::max(maxX, startCorners[i].x);
                    minY = std::min(minY, startCorners[i].y);
                    maxY = std::max(maxY, startCorners[i].y);
                }
            }
            const double marginX = 7.5 * dpr / r.w;
            const double marginY = 7.5 * dpr / r.h;
            const double minDx = marginX - minX, maxDx = 1.0 - marginX - maxX;
            const double minDy = marginY - minY, maxDy = 1.0 - marginY - maxY;
            const bool allowOutside =
                shiftHeld;
            if (shiftHeld && shouldLogShiftDrag())
                blog(LOG_INFO,
                     "[3D PinFX][SHIFT] mode=whole eventMods=0x%x appShift=%d "
                     "delta=(%.5f,%.5f) visibleBounds=(%.5f,%.5f,%.5f,%.5f)",
                     (unsigned)eventModifiers, shiftHeld, dx, dy,
                     minX, minY, maxX, maxY);
            if (!allowOutside) {
                auto constrainAxis = [](double delta, double minDelta,
                                         double maxDelta, double currentMin,
                                         double currentMax, double margin,
                                         double upperMargin) {
                    if (minDelta <= maxDelta)
                        return std::clamp(delta, minDelta, maxDelta);
                    // The quad is already wider/taller than the permitted
                    // canvas area. Do not freeze it: allow motion back from
                    // whichever boundary the requested direction approaches.
                    if (currentMin < margin && delta < 0.0)
                        return 0.0;
                    if (currentMax > upperMargin && delta > 0.0)
                        return 0.0;
                    return delta;
                };
                dx = constrainAxis(dx, minDx, maxDx, minX, maxX,
                                   marginX, 1.0-marginX);
                dy = constrainAxis(dy, minDy, maxDy, minY, maxY,
                                   marginY, 1.0-marginY);
            }

            Corners moved{};
            for (int i = 0; i < 4; ++i) {
                moved[i] = {dragStartCorners[i * 2] + dx,
                            dragStartCorners[i * 2 + 1] + dy};
            }
            writeCorners(filter, moved);
            if (displayWidget)
                displayWidget->update();
        } else if (r.w > 0.0 && r.h > 0.0 && draggingEdge >= 0) {
            const Corners corners = readCorners(filter);
            const double currentX = (mouse->position().x()*dpr-r.x)/r.w;
            const double currentY = (mouse->position().y()*dpr-r.y)/r.h;
            const double rawDx = currentX-dragStartX;
            const double rawDy = currentY-dragStartY;
            const double inset=(1.0-zoom)*0.5;
            const Point inner[4]={
                {inset,inset},{1.0-inset,inset},
                {1.0-inset,1.0-inset},{inset,1.0-inset}
            };
            Corners startCorners{}, visible{}, candidate{};
            for (int i=0;i<4;++i)
                startCorners[i]={dragStartCorners[i*2],dragStartCorners[i*2+1]};
            double startHomography[8];
            if (solveHomography(startCorners,startHomography)) {
                for (int i=0;i<4;++i) {
                    const Point p=mapPoint(startHomography,inner[i].x,inner[i].y);
                    visible[i]={p.x,p.y};
                }
                candidate=visible;
                const int next=(draggingEdge+1)%4;
                // Default: move perpendicular to the edge. With Shift:
                // move parallel to the edge. The modifier is checked live,
                // so it can be pressed/released during an active drag.
                const Vec2 edgeVector{
                    (visible[next].x-visible[draggingEdge].x)*r.w,
                    (visible[next].y-visible[draggingEdge].y)*r.h
                };
                const double edgeLength=std::hypot(edgeVector.x,edgeVector.y);
                if (edgeLength>1.0e-8) {
                    const double tx=edgeVector.x/edgeLength;
                    const double ty=edgeVector.y/edgeLength;
                    const bool alongEdge =
                        shiftHeld;
                    const double axisX=alongEdge ? tx : -ty;
                    const double axisY=alongEdge ? ty : tx;

                    // Keep the cursor aligned with the active movement axis:
                    // normal drag = perpendicular cursor, Shift drag = parallel cursor.
                    displayWidget->setCursor(
                        std::abs(axisX) >= std::abs(axisY)
                            ? Qt::SizeHorCursor : Qt::SizeVerCursor);

                    const double distance=(rawDx*r.w)*axisX+
                                          (rawDy*r.h)*axisY;
                    const double dx=axisX*distance/r.w;
                    const double dy=axisY*distance/r.h;
                    for (const int index : {draggingEdge,next}) {
                        candidate[index].x+=dx;
                        candidate[index].y+=dy;
                    }
                }
                const double marginX = 7.5 * dpr / r.w;
                const double marginY = 7.5 * dpr / r.h;
                const bool allowOutside =
                    shiftHeld;
                const Corners limited=constrainEdgeMove(
                    visible,candidate,draggingEdge,marginX,marginY,allowOutside);
                if (shiftHeld && shouldLogShiftDrag())
                    blog(LOG_INFO,
                         "[3D PinFX][SHIFT] mode=edge index=%d eventMods=0x%x "
                         "appShift=%d axis=(%.4f,%.4f) rawDelta=(%.5f,%.5f) "
                         "candidateA=(%.5f,%.5f) candidateB=(%.5f,%.5f) "
                         "limitedA=(%.5f,%.5f) limitedB=(%.5f,%.5f)",
                         draggingEdge, (unsigned)eventModifiers, shiftHeld,
                         axisX, axisY, rawDx, rawDy,
                         candidate[draggingEdge].x, candidate[draggingEdge].y,
                         candidate[next].x, candidate[next].y,
                         limited[draggingEdge].x, limited[draggingEdge].y,
                         limited[next].x, limited[next].y);
                Point src[4],dst[4];
                for (int i=0;i<4;++i) {
                    src[i]=inner[i];
                    dst[i]={limited[i].x,limited[i].y};
                }
                double adjusted[8];
                const bool homographySolved =
                    solveHomographyFromPoints(src,dst,adjusted);
                if (shiftHeld && shouldLogShiftDrag())
                    blog(LOG_INFO,"[3D PinFX][SHIFT] mode=edge homographySolved=%d",
                         homographySolved);
                if (homographySolved) {
                    const Point unit[4]={{0,0},{1,0},{1,1},{0,1}};
                    Corners updated{};
                    for (int i=0;i<4;++i) {
                        const Point p=mapPoint(adjusted,unit[i].x,unit[i].y);
                        updated[i]={p.x,p.y};
                    }
                    writeCorners(filter,updated);
                }
            }
            if (displayWidget)
                displayWidget->update();
        } else if (r.w > 0.0 && r.h > 0.0 && draggingCorner >= 0) {
            Corners corners = readCorners(filter);
            const bool allowOutside =
                shiftHeld;
            const double rawTargetX = (mouse->position().x()*dpr-r.x)/r.w;
            const double rawTargetY = (mouse->position().y()*dpr-r.y)/r.h;
            const double targetX = allowOutside
                ? rawTargetX : std::clamp(rawTargetX,0.0,1.0);
            const double targetY = allowOutside
                ? rawTargetY : std::clamp(rawTargetY,0.0,1.0);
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
                const double marginX = 7.5 * dpr / r.w;
                const double marginY = 7.5 * dpr / r.h;
                candidate[draggingCorner]={
                    allowOutside ? targetX : std::clamp(targetX,marginX,1.0-marginX),
                    allowOutside ? targetY : std::clamp(targetY,marginY,1.0-marginY)
                };

                // Shift bypasses the canvas bounds, but never permits the
                // quad to become degenerate or invert its winding.
                const Corners limited=constrainCornerMove(
                    visible,candidate,draggingCorner,marginX,marginY,allowOutside);
                if (shiftHeld && shouldLogShiftDrag())
                    blog(LOG_INFO,
                         "[3D PinFX][SHIFT] mode=corner index=%d eventMods=0x%x "
                         "appShift=%d rawTarget=(%.5f,%.5f) limited=(%.5f,%.5f)",
                         draggingCorner, (unsigned)eventModifiers, shiftHeld,
                         rawTargetX, rawTargetY,
                         limited[draggingCorner].x, limited[draggingCorner].y);

                Point src[4],dst[4];
                for (int i=0;i<4;++i) {
                    src[i]=inner[i];
                    dst[i]={limited[i].x,limited[i].y};
                }

                double adjusted[8];
                const bool homographySolved =
                    solveHomographyFromPoints(src,dst,adjusted);
                if (shiftHeld && shouldLogShiftDrag())
                    blog(LOG_INFO,"[3D PinFX][SHIFT] mode=corner homographySolved=%d",
                         homographySolved);
                if (homographySolved) {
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

    if (event->type() == QEvent::MouseButtonRelease &&
        (draggingCorner >= 0 || draggingEdge >= 0 || draggingWhole)) {
        auto *mouse = static_cast<QMouseEvent *>(event);
        if (mouse->button() == Qt::LeftButton) {
            draggingCorner = -1;
            draggingEdge = -1;
            draggingWhole = false;
            if (displayWidget) {
                displayWidget->releaseMouse();
                displayWidget->unsetCursor();
            }
            mouse->accept();
            return true;
        }
    }

    return QObject::eventFilter(watched, event);
}
