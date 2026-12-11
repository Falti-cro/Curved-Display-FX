#include <obs-module.h>
#include <obs.h>
#include <obs-source.h>
#include <obs-properties.h>
#include <obs-frontend-api.h>
#include <QApplication>
#include <QDialog>
#include <QWidget>
#include <QPainter>
#include <QMouseEvent>
#include <QVBoxLayout>
#include <QDialogButtonBox>
#include <QLabel>
#include <QImage>
#include <QMutex>
#include <QMutexLocker>
#include <QEventLoop>
#include <QTimer>
#include <QFileDialog>
#include <QMessageBox>
#include <unordered_map>
#include <cstdint>
#include "curved-surface-geometry.hpp"
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include <atomic>
#include <QPointF>

OBS_DECLARE_MODULE()
#ifndef PLUGIN_BUILD_VERSION
#define PLUGIN_BUILD_VERSION "development"
#endif

namespace {
class ContourCanvas final : public QWidget {
public:
    explicit ContourCanvas(const QPixmap &pix, QWidget *parent=nullptr):QWidget(parent),snapshot(pix) { setMinimumSize(640,360); setMouseTracking(true); }
    std::vector<QPointF> points;
    bool finished=false;
protected:
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.fillRect(rect(),Qt::black);
        QSize fitted=snapshot.size(); fitted.scale(size(),Qt::KeepAspectRatio);
        QRect target(QPoint((width()-fitted.width())/2,(height()-fitted.height())/2),fitted);
        p.drawPixmap(target,snapshot);
        p.setRenderHint(QPainter::Antialiasing,true);
        QPen pen(QColor(255,205,0),2); p.setPen(pen); p.setBrush(QColor(255,205,0));
        for(size_t i=0;i<points.size();++i) {
            QPointF q(target.left()+points[i].x()*target.width(),target.top()+points[i].y()*target.height());
            if(i) p.drawLine(QPointF(target.left()+points[i-1].x()*target.width(),target.top()+points[i-1].y()*target.height()),q);
            p.drawEllipse(q,5,5);
        }
        if(finished&&points.size()>2) p.drawLine(QPointF(target.left()+points.back().x()*target.width(),target.top()+points.back().y()*target.height()),QPointF(target.left()+points.front().x()*target.width(),target.top()+points.front().y()*target.height()));
    }
    void mousePressEvent(QMouseEvent *e) override {
        QSize fitted=snapshot.size(); fitted.scale(size(),Qt::KeepAspectRatio);
        QRect target(QPoint((width()-fitted.width())/2,(height()-fitted.height())/2),fitted);
        if(e->button()==Qt::RightButton){finished=true;emit update();return;}
        if(e->button()==Qt::LeftButton&&target.contains(e->position().toPoint())&&points.size()<128){
            points.emplace_back((e->position().x()-target.left())/target.width(),(e->position().y()-target.top())/target.height()); update();
        }
    }
private:
    QPixmap snapshot;
};
struct CurvedDisplayFilter;
bool capture_preview_contour(CurvedDisplayFilter *filter);
struct CurvedDisplayFilter {
    obs_source_t *source=nullptr;
    gs_texrender_t *capture=nullptr, *aa=nullptr;
    enum gs_color_space space=GS_CS_SRGB;
    bool processed=false;
    std::atomic<bool> captureRequested{false};
    QMutex snapshotMutex;
    QImage captureSnapshot;
    float horizontalScale=100.0f;
    std::vector<curved_display::geometry::Vec2> importedVertices;
    std::vector<curved_display::geometry::Vec2> importedUvs;
    std::vector<unsigned> importedIndices;
    bool importedSurfaceValid=false;
    curved_display::geometry::Surface importedSurface=curved_display::geometry::flat_rectangle();
    curved_display::geometry::Surface surface=curved_display::geometry::flat_rectangle();
};

bool capture_preview_contour(CurvedDisplayFilter *filter) {
    if (!filter || !filter->source)
        return false;

    // Ask the OBS render thread for one frame from the filter's actual input
    // texture. The UI thread waits in a nested event loop while OBS continues
    // rendering; no desktop/window screenshot is involved.
    {
        QMutexLocker lock(&filter->snapshotMutex);
        filter->captureSnapshot = QImage();
    }
    filter->captureRequested.store(true, std::memory_order_release);

    QEventLoop waitLoop;
    QTimer poll;
    poll.setInterval(10);
    QObject::connect(&poll, &QTimer::timeout, &waitLoop, [&]() {
        QMutexLocker lock(&filter->snapshotMutex);
        if (!filter->captureSnapshot.isNull())
            waitLoop.quit();
    });
    QTimer::singleShot(4000, &waitLoop, &QEventLoop::quit);
    poll.start();
    waitLoop.exec();
    poll.stop();

    QImage captured;
    {
        QMutexLocker lock(&filter->snapshotMutex);
        captured = filter->captureSnapshot.copy();
    }
    if (captured.isNull()) {
        blog(LOG_WARNING, "[curved fx] Timed out waiting for an OBS source frame for contour capture");
        return false;
    }

    QWidget *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
    QDialog dialog(mainWindow);
    dialog.setWindowTitle("Curved Display FX - Capture Target Contour");
    dialog.resize(qMin(1200, mainWindow ? mainWindow->width() : 1200),
                  qMin(800, mainWindow ? mainWindow->height() : 800));
    auto *layout = new QVBoxLayout(&dialog);
    auto *canvas = new ContourCanvas(QPixmap::fromImage(captured), &dialog);
    layout->addWidget(canvas, 1);
    auto *hint = new QLabel("Left-click to add contour points. Right-click to finish, then press Apply.", &dialog);
    layout->addWidget(hint);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted || canvas->points.size() < 3)
        return false;

    obs_data_t *settings = obs_source_get_settings(filter->source);
    obs_data_set_int(settings, "contour_count", (long long)canvas->points.size());
    for (size_t i = 0; i < canvas->points.size(); ++i) {
        const std::string x = "contour_" + std::to_string(i) + "_x";
        const std::string y = "contour_" + std::to_string(i) + "_y";
        obs_data_set_double(settings, x.c_str(), canvas->points[i].x());
        obs_data_set_double(settings, y.c_str(), canvas->points[i].y());
    }
    obs_source_update(filter->source, settings);
    obs_data_release(settings);
    blog(LOG_INFO, "[curved fx] Captured %zu contour points from OBS source texture (%dx%d)",
         canvas->points.size(), captured.width(), captured.height());
    return true;
}

struct BoundaryEdge { int x1,y1,x2,y2; };
static uint64_t point_key(int x,int y) {
    return (uint64_t)(uint32_t)x | ((uint64_t)(uint32_t)y << 32);
}
static double contour_area(const std::vector<QPointF> &p) {
    double a=0;
    for(size_t i=0;i<p.size();++i) {
        const auto &q=p[i], &r=p[(i+1)%p.size()];
        a+=q.x()*r.y()-r.x()*q.y();
    }
    return a*0.5;
}
static bool extract_alpha_contour(const QImage &input,std::vector<QPointF> &result) {
    result.clear();
    if(input.isNull()||!input.hasAlphaChannel()||input.width()>4096||input.height()>4096)
        return false;
    const int w=input.width(),h=input.height();
    QImage image=input.convertToFormat(QImage::Format_ARGB32);
    const size_t count=(size_t)w*h;
    std::vector<uint8_t> transparent(count,0),visited(count,0);
    for(int y=0;y<h;++y) {
        const QRgb *row=reinterpret_cast<const QRgb*>(image.constScanLine(y));
        for(int x=0;x<w;++x) transparent[(size_t)y*w+x]=(qAlpha(row[x])<=24)?1:0;
    }
    std::vector<uint32_t> queue,largest;
    queue.reserve(count/8);
    for(size_t seed=0;seed<count;++seed) {
        if(!transparent[seed]||visited[seed]) continue;
        queue.clear(); queue.push_back((uint32_t)seed); visited[seed]=1;
        for(size_t head=0;head<queue.size();++head) {
            uint32_t i=queue[head]; int x=(int)(i%(uint32_t)w),y=(int)(i/(uint32_t)w);
            const int nx[4]={x-1,x+1,x,x},ny[4]={y,y,y-1,y+1};
            for(int d=0;d<4;++d) if(nx[d]>=0&&nx[d]<w&&ny[d]>=0&&ny[d]<h) {
                size_t ni=(size_t)ny[d]*w+nx[d];
                if(transparent[ni]&&!visited[ni]) {visited[ni]=1;queue.push_back((uint32_t)ni);}
            }
        }
        if(queue.size()>largest.size()) largest=queue;
    }
    if(largest.size()<16) return false;
    std::vector<uint8_t> selected(count,0);
    for(uint32_t i:largest) selected[i]=1;
    std::vector<BoundaryEdge> edges;
    edges.reserve(largest.size()*2);
    for(uint32_t i:largest) {
        int x=(int)(i%(uint32_t)w),y=(int)(i/(uint32_t)w);
        auto empty=[&](int nx,int ny){return nx<0||nx>=w||ny<0||ny>=h||!selected[(size_t)ny*w+nx];};
        if(empty(x,y-1)) edges.push_back({x,y,x+1,y});
        if(empty(x+1,y)) edges.push_back({x+1,y,x+1,y+1});
        if(empty(x,y+1)) edges.push_back({x+1,y+1,x,y+1});
        if(empty(x-1,y)) edges.push_back({x,y+1,x,y});
    }
    std::unordered_map<uint64_t,std::vector<size_t>> outgoing;
    outgoing.reserve(edges.size());
    for(size_t i=0;i<edges.size();++i) outgoing[point_key(edges[i].x1,edges[i].y1)].push_back(i);
    std::vector<uint8_t> used(edges.size(),0);
    std::vector<QPointF> best;
    for(size_t seed=0;seed<edges.size();++seed) {
        if(used[seed]) continue;
        std::vector<QPointF> loop;
        size_t current=seed;
        const int startX=edges[seed].x1,startY=edges[seed].y1;
        for(size_t guard=0;guard<=edges.size();++guard) {
            if(used[current]) break;
            used[current]=1;
            const auto &e=edges[current];
            loop.emplace_back(e.x1,e.y1);
            if(e.x2==startX&&e.y2==startY) break;
            auto it=outgoing.find(point_key(e.x2,e.y2));
            if(it==outgoing.end()) {loop.clear();break;}
            size_t next=edges.size();
            for(size_t candidate:it->second) if(!used[candidate]) {next=candidate;break;}
            if(next==edges.size()) {loop.clear();break;}
            current=next;
        }
        if(loop.size()>=3&&std::abs(contour_area(loop))>std::abs(contour_area(best))) best=std::move(loop);
    }
    if(best.size()<3) return false;
    // Uniform perimeter resampling bounds the polygon to the renderer's
    // current 128-vertex triangulation limit while retaining the silhouette.
    const size_t target=std::min<size_t>(128,best.size());
    std::vector<double> cumulative(best.size()+1,0.0);
    for(size_t i=0;i<best.size();++i) {
        const auto &a=best[i],&b=best[(i+1)%best.size()];
        cumulative[i+1]=cumulative[i]+std::hypot(b.x()-a.x(),b.y()-a.y());
    }
    const double perimeter=cumulative.back();
    if(perimeter<1.0) return false;
    result.reserve(target);
    size_t edge=0;
    for(size_t k=0;k<target;++k) {
        double d=perimeter*(double)k/(double)target;
        while(edge+1<best.size()&&cumulative[edge+1]<d) ++edge;
        const auto &a=best[edge],&b=best[(edge+1)%best.size()];
        double len=cumulative[edge+1]-cumulative[edge];
        double t=len>0?(d-cumulative[edge])/len:0;
        result.emplace_back((a.x()+(b.x()-a.x())*t)/w,(a.y()+(b.y()-a.y())*t)/h);
    }
    return result.size()>=3;
}
bool import_png_template(obs_properties_t*,obs_property_t*,void *data) {
    auto *filter=static_cast<CurvedDisplayFilter*>(data);
    if(!filter||!filter->source) return false;
    QWidget *parent=static_cast<QWidget*>(obs_frontend_get_main_window());
    const QString file=QFileDialog::getOpenFileName(parent,"Import transparent studio template",QString(),"PNG images (*.png)");
    if(file.isEmpty()) return false;
    QImage image(file);
    if(image.isNull()) {
        QMessageBox::warning(parent,"Curved FX","The selected PNG could not be loaded.");
        return false;
    }
    if(!image.hasAlphaChannel()) {
        QMessageBox::warning(parent,"Curved FX","This PNG has no alpha channel. The LED opening must be transparent.");
        return false;
    }
    std::vector<QPointF> contour;
    if(!extract_alpha_contour(image,contour)) {
        QMessageBox::warning(parent,"Curved FX","No usable transparent region was found. The largest transparent region must contain at least 16 pixels; maximum image size is 4096 x 4096.");
        return false;
    }
    obs_data_t *settings=obs_source_get_settings(filter->source);
    obs_data_set_int(settings,"contour_count",(long long)contour.size());
    obs_data_set_bool(settings,"template_imported",true);
    for(size_t i=0;i<contour.size();++i) {
        const std::string x="contour_"+std::to_string(i)+"_x";
        const std::string y="contour_"+std::to_string(i)+"_y";
        obs_data_set_double(settings,x.c_str(),contour[i].x());
        obs_data_set_double(settings,y.c_str(),contour[i].y());
    }
    obs_source_update(filter->source,settings);
    obs_data_release(settings);
    blog(LOG_INFO,"[curved fx] Imported PNG template '%s': %zu contour points from %dx%d alpha mask",
         file.toUtf8().constData(),contour.size(),image.width(),image.height());
    QMessageBox::information(parent,"Curved FX",QString("Template imported.\\nDetected %1 contour points from %2 x %3 pixels.").arg(contour.size()).arg(image.width()).arg(image.height()));
    return true;
}

const char *filter_name(void*) { return "Curved FX"; }
void load(CurvedDisplayFilter *c, obs_data_t *s) {
    using namespace curved_display::geometry;
    c->horizontalScale=(float)obs_data_get_double(s,"horizontal_scale");
    Surface surface=flat_rectangle();
    CubicBezier *curves[]={&surface.top,&surface.right,&surface.bottom,&surface.left};
    const char *names[]={"top","right","bottom","left"};
    for(size_t i=0;i<4;++i) {
        const auto read=[&](const char *axis) {
            const std::string key=std::string(names[i])+axis;
            return obs_data_get_double(s,key.c_str());
        };
        curves[i]->p1={read("_p1_x"),read("_p1_y")};
        curves[i]->p2={read("_p2_x"),read("_p2_y")};
    }
    c->surface=surface;
    c->importedSurfaceValid=false;
    c->importedVertices.clear();
    c->importedUvs.clear();
    c->importedIndices.clear();
    const long long count=obs_data_get_int(s,"contour_count");
    if(obs_data_get_bool(s,"template_imported") && count>=3 && count<=128) {
        c->importedVertices.reserve((size_t)count);
        for(long long i=0;i<count;++i) {
            const std::string xKey="contour_"+std::to_string(i)+"_x";
            const std::string yKey="contour_"+std::to_string(i)+"_y";
            curved_display::geometry::Vec2 point{
                obs_data_get_double(s,xKey.c_str()),
                obs_data_get_double(s,yKey.c_str())
            };
            if(!curved_display::geometry::finite(point) ||
               point.x<0.0 || point.x>1.0 || point.y<0.0 || point.y>1.0) {
                c->importedVertices.clear();
                break;
            }
            c->importedVertices.push_back(point);
        }
        if(c->importedVertices.size()==(size_t)count) {
            double minX=1.0,minY=1.0,maxX=0.0,maxY=0.0;
            for(const auto &point:c->importedVertices) {
                minX=std::min(minX,point.x); minY=std::min(minY,point.y);
                maxX=std::max(maxX,point.x); maxY=std::max(maxY,point.y);
            }
            if(maxX-minX>1e-8 && maxY-minY>1e-8) {
                // Convert full-studio PNG coordinates into LED-local coordinates
                // so the imported target fills the filter output frame.
                for(auto &point:c->importedVertices) {
                    point.x=(point.x-minX)/(maxX-minX);
                    point.y=(point.y-minY)/(maxY-minY);
                }
                c->importedUvs.reserve(c->importedVertices.size());
                for(const auto &point:c->importedVertices)
                    c->importedUvs.push_back(point);
                if(!curved_display::geometry::triangulate(c->importedVertices,c->importedIndices)) {
                    c->importedVertices.clear();
                    c->importedUvs.clear();
                    c->importedIndices.clear();
                }
            } else {
                c->importedVertices.clear();
            }
        }
        if(c->importedVertices.size()==(size_t)count)
            c->importedSurfaceValid=curved_display::geometry::surface_from_contour(c->importedVertices,c->importedSurface);
    }
}
void *create(obs_data_t *s, obs_source_t *source) {
    auto *c=new CurvedDisplayFilter; c->source=source; load(c,s); return c;
}
void destroy(void *data) {
    auto *c=(CurvedDisplayFilter*)data;
    if(c->capture||c->aa){obs_enter_graphics();if(c->capture)gs_texrender_destroy(c->capture);if(c->aa)gs_texrender_destroy(c->aa);obs_leave_graphics();}
    delete c;
}
void update(void *data,obs_data_t *s){load((CurvedDisplayFilter*)data,s);}
bool start_capture(obs_properties_t*,obs_property_t*,void *data){auto *c=(CurvedDisplayFilter*)data;if(!c||!c->source)return false;return capture_preview_contour(c);}
obs_properties_t *properties(void *data) {
    auto *p=obs_properties_create();
    obs_properties_add_button2(p,"import_template","Import PNG Studio Template (transparent LED area)",import_png_template,data);
    obs_properties_add_button2(p,"capture_target","Capture Target Contour (left-click points, right-click finish)",start_capture,data);
    obs_properties_add_float_slider(p,"horizontal_scale","Horizontal Scale (%)",50,150,1);
    const char *names[]={"top","right","bottom","left"};
    const char *labels[]={"Top boundary","Right boundary","Bottom boundary","Left boundary"};
    const char *axes[]={"_p1_x","_p1_y","_p2_x","_p2_y"};
    const char *axisLabels[]={"Control 1 X","Control 1 Y","Control 2 X","Control 2 Y"};
    for(size_t i=0;i<4;++i) {
        obs_properties_t *group=obs_properties_create();
        for(size_t j=0;j<4;++j) {
            const std::string key=std::string(names[i])+axes[j];
            obs_properties_add_float_slider(group,key.c_str(),axisLabels[j],-1.0,2.0,0.005);
        }
        obs_properties_add_group(p,names[i],labels[i],OBS_GROUP_NORMAL,group);
    }
    return p;
}
void defaults(obs_data_t *s) {
    using namespace curved_display::geometry;
    obs_data_set_default_double(s,"horizontal_scale",100);
    obs_data_set_default_int(s,"contour_count",0);
    obs_data_set_default_bool(s,"capture_contour",false);
    const Surface surface=flat_rectangle();
    const CubicBezier *curves[]={&surface.top,&surface.right,&surface.bottom,&surface.left};
    const char *names[]={"top","right","bottom","left"};
    const char *axes[]={"_p1_x","_p1_y","_p2_x","_p2_y"};
    for(size_t i=0;i<4;++i) {
        const double values[]={curves[i]->p1.x,curves[i]->p1.y,curves[i]->p2.x,curves[i]->p2.y};
        for(size_t j=0;j<4;++j) {
            const std::string key=std::string(names[i])+axes[j];
            obs_data_set_default_double(s,key.c_str(),values[j]);
        }
    }
}
const char *technique(enum gs_color_space current,enum gs_color_space source,float *m) {
    *m=1.0f;
    if(source==GS_CS_SRGB||source==GS_CS_SRGB_16F) {
        if(current==GS_CS_709_SCRGB){*m=obs_get_video_sdr_white_level()/80.0f;return "DrawMultiply";}
    } else if(source==GS_CS_709_EXTENDED) {
        if(current==GS_CS_SRGB||current==GS_CS_SRGB_16F)return "DrawTonemap";
        if(current==GS_CS_709_SCRGB){*m=obs_get_video_sdr_white_level()/80.0f;return "DrawMultiply";}
    } else if(source==GS_CS_709_SCRGB) {
        if(current==GS_CS_SRGB||current==GS_CS_SRGB_16F){*m=80.0f/obs_get_video_sdr_white_level();return "DrawMultiplyTonemap";}
        if(current==GS_CS_709_EXTENDED){*m=80.0f/obs_get_video_sdr_white_level();return "DrawMultiply";}
    }
    return "Draw";
}
curved_display::geometry::Surface make_surface(const CurvedDisplayFilter *c,uint32_t w,uint32_t h) {
    UNUSED_PARAMETER(w);
    UNUSED_PARAMETER(h);
    return c->surface;
}
void vertex(CurvedDisplayFilter *c,const curved_display::geometry::Surface &surface,
            double u,double v,uint32_t w,uint32_t h) {
    using namespace curved_display::geometry;
    Vec2 p{};
    if(!evaluate(surface,u,v,p)) p={u,v};
    const double scale=std::clamp((double)c->horizontalScale/100.0,0.5,1.5);
    const double x=0.5+(p.x-0.5)*scale;
    gs_color(0xFFFFFFFF);
    gs_texcoord((float)u,(float)v,0);
    gs_vertex2f((float)(x*w),(float)(p.y*h));
}
void mesh(CurvedDisplayFilter *c,uint32_t w,uint32_t h,const char *tech) {
    UNUSED_PARAMETER(c); UNUSED_PARAMETER(w); UNUSED_PARAMETER(h); UNUSED_PARAMETER(tech);
}
void draw(CurvedDisplayFilter *c,uint32_t w,uint32_t h) {
    gs_texture_t *src=gs_texrender_get_texture(c->capture); if(!src) return;
    auto *effect=obs_get_base_effect(OBS_EFFECT_DEFAULT);
    auto *image=gs_effect_get_param_by_name(effect,"image");
    float multiplier=1.0f; const char *tech=technique(gs_get_color_space(),c->space,&multiplier);
    const auto surface=make_surface(c,w,h);
    constexpr unsigned divisions=48;
    const double scale=std::clamp((double)c->horizontalScale/100.0,0.5,1.5);
    auto emitVertex=[&](double u,double v) {
        curved_display::geometry::Vec2 p{u,v};
        if(!curved_display::geometry::evaluate(surface,u,v,p)) p={u,v};
        p.x=0.5+(p.x-0.5)*scale;
        gs_color(0xFFFFFFFF); gs_texcoord((float)u,(float)v,0);
        gs_vertex2f((float)(p.x*w),(float)(p.y*h));
    };
    auto render=[&]() {
        gs_effect_set_texture_srgb(image,src);
        gs_effect_set_float(gs_effect_get_param_by_name(effect,"multiplier"),multiplier);
        while(gs_effect_loop(effect,tech)) {
            gs_render_start(true);
            auto activeSurface=c->importedSurfaceValid?c->importedSurface:surface;
            if(c->importedSurfaceValid) {
                // Apply the slider deltas relative to the default rectangle
                // to the four boundaries fitted from the imported PNG.
                const auto defaults=curved_display::geometry::flat_rectangle();
                auto apply=[&](curved_display::geometry::CubicBezier &dst,
                               const curved_display::geometry::CubicBezier &current,
                               const curved_display::geometry::CubicBezier &base) {
                    dst.p1=dst.p1+(current.p1-base.p1);
                    dst.p2=dst.p2+(current.p2-base.p2);
                };
                apply(activeSurface.top,surface.top,defaults.top);
                apply(activeSurface.right,surface.right,defaults.right);
                apply(activeSurface.bottom,surface.bottom,defaults.bottom);
                apply(activeSurface.left,surface.left,defaults.left);
                if(!curved_display::geometry::valid(activeSurface))
                    activeSurface=c->importedSurface;
            }
            auto drawVertex=[&](double u,double v) {
                curved_display::geometry::Vec2 p{u,v};
                if(!curved_display::geometry::evaluate(activeSurface,u,v,p)) p={u,v};
                p.x=0.5+(p.x-0.5)*scale;
                gs_color(0xFFFFFFFF); gs_texcoord((float)u,(float)v,0);
                gs_vertex2f((float)(p.x*w),(float)(p.y*h));
            };
            for(unsigned y=0;y<divisions;++y) for(unsigned x=0;x<divisions;++x) {
                const double u0=(double)x/divisions,u1=(double)(x+1)/divisions;
                const double v0=(double)y/divisions,v1=(double)(y+1)/divisions;
                // Full source UV range is mapped onto the curved Coons patch.
                drawVertex(u0,v0); drawVertex(u1,v0); drawVertex(u1,v1);
                drawVertex(u0,v0); drawVertex(u1,v1); drawVertex(u0,v1);
            }
            gs_render_stop(GS_TRIS);
        }
    };
    const auto current=gs_get_color_space(); const auto format=gs_get_format_from_space(current);
    constexpr uint32_t aaScale=2; const uint32_t aw=w*aaScale,ah=h*aaScale;
    if(!c->aa||gs_texrender_get_format(c->aa)!=format) {
        if(c->aa) gs_texrender_destroy(c->aa);
        c->aa=gs_texrender_create(format,GS_ZS_NONE);
    } else gs_texrender_reset(c->aa);
    if(c->aa&&gs_texrender_begin_with_color_space(c->aa,aw,ah,current)) {
        gs_viewport_push(); gs_projection_push(); gs_matrix_push();
        gs_set_viewport(0,0,(int)aw,(int)ah); gs_ortho(0,(float)aw,0,(float)ah,-100,100);
        struct vec4 clear; vec4_zero(&clear); gs_clear(GS_CLEAR_COLOR,&clear,0,0);
        const bool oldSrgb=gs_framebuffer_srgb_enabled(); gs_enable_framebuffer_srgb(true);
        gs_blend_state_push();
        gs_blend_function_separate(GS_BLEND_ONE,GS_BLEND_INVSRCALPHA,GS_BLEND_ONE,GS_BLEND_INVSRCALPHA);
        render(); gs_blend_state_pop();
        gs_matrix_pop(); gs_projection_pop(); gs_viewport_pop(); gs_texrender_end(c->aa);
        gs_enable_framebuffer_srgb(oldSrgb);
        auto *texture=gs_texrender_get_texture(c->aa);
        if(texture) {
            gs_effect_set_texture_srgb(image,texture);
            gs_effect_set_float(gs_effect_get_param_by_name(effect,"multiplier"),1.0f);
            gs_sampler_info si{}; si.filter=GS_FILTER_LINEAR; si.address_u=GS_ADDRESS_CLAMP; si.address_v=GS_ADDRESS_CLAMP;
            auto *sampler=gs_samplerstate_create(&si); if(sampler) gs_effect_set_next_sampler(image,sampler);
            const bool previous=gs_framebuffer_srgb_enabled(); gs_enable_framebuffer_srgb(true);
            while(gs_effect_loop(effect,"Draw")) gs_draw_sprite(texture,0,w,h);
            if(sampler) gs_samplerstate_destroy(sampler); gs_enable_framebuffer_srgb(previous); return;
        }
    }
    gs_viewport_push(); gs_projection_push(); gs_matrix_push();
    gs_ortho(0,(float)w,0,(float)h,-100,100); render();
    gs_matrix_pop(); gs_projection_pop(); gs_viewport_pop();
}
void video_render(void *data,gs_effect_t *effect) {
    UNUSED_PARAMETER(effect);auto *c=(CurvedDisplayFilter*)data;
    obs_source_t *target=obs_filter_get_target(c->source),*parent=obs_filter_get_parent(c->source);
    if(!target||!parent){obs_source_skip_video_filter(c->source);return;}
    uint32_t w=obs_source_get_base_width(target),h=obs_source_get_base_height(target);if(!w||!h){obs_source_skip_video_filter(c->source);return;}
    if(c->processed){draw(c,w,h);return;}
    const enum gs_color_space spaces[]={GS_CS_SRGB,GS_CS_SRGB_16F,GS_CS_709_EXTENDED};
    auto space=obs_source_get_color_space(target,OBS_COUNTOF(spaces),spaces);auto fmt=gs_get_format_from_space(space);
    if(!c->capture||gs_texrender_get_format(c->capture)!=fmt){if(c->capture)gs_texrender_destroy(c->capture);c->capture=gs_texrender_create(fmt,GS_ZS_NONE);}else gs_texrender_reset(c->capture);
    if(c->capture&&gs_texrender_begin_with_color_space(c->capture,w,h,space)){
        // Keep the source-capture setup identical to the proven 3D PinFX path.
        // OBS sources render in their own pixel coordinate system; the matrix
        // below maps those source pixels into this capture texture.
        gs_viewport_push();
        gs_matrix_push();
        gs_blend_state_push();
        gs_reset_blend_state();
        gs_enable_blending(false);
        gs_blend_function(GS_BLEND_ONE,GS_BLEND_ZERO);

        const float fw=(float)w;
        const float fh=(float)h;
        struct vec4 clear;
        vec4_zero(&clear);
        gs_clear(GS_CLEAR_COLOR,&clear,0.0f,0);
        gs_ortho(-1.0f,1.0f,-1.0f,1.0f,
                 -(float)(1<<22),(float)(1<<22));

        // Exact identity transform used by 3D PinFX before it applies its
        // homography. Curved Display FX replaces only the later mapping.
        gs_matrix_translate3f(-1.0f,-1.0f,0.0f);
        gs_matrix_scale3f(2.0f/fw,2.0f/fh,1.0f);

        const uint32_t flags=obs_source_get_output_flags(target);
        const bool custom=(flags&OBS_SOURCE_CUSTOM_DRAW)!=0;
        const bool async=(flags&OBS_SOURCE_ASYNC)!=0;
        if(target==parent&&!custom&&!async)
            obs_source_default_render(target);
        else
            obs_source_video_render(target);

        gs_blend_state_pop();
        gs_matrix_pop();
        gs_viewport_pop();
        gs_texrender_end(c->capture);

        // Stage exactly one frame from the same OBS texture used by the filter.
        // This readback happens only on demand, not on every rendered frame.
        if (c->captureRequested.exchange(false, std::memory_order_acq_rel)) {
            gs_stagesurf_t *staging = gs_stagesurface_create(w, h, GS_BGRA);
            if (staging) {
                gs_stage_texture(staging, gs_texrender_get_texture(c->capture));
                uint8_t *pixels = nullptr;
                uint32_t linesize = 0;
                if (gs_stagesurface_map(staging, &pixels, &linesize)) {
                    QImage frame(pixels, (int)w, (int)h, (int)linesize, QImage::Format_ARGB32);
                    QMutexLocker lock(&c->snapshotMutex);
                    c->captureSnapshot = frame.copy();
                    gs_stagesurface_unmap(staging);
                } else {
                    blog(LOG_WARNING, "[curved fx] Could not map staged OBS source frame");
                }
                gs_stagesurface_destroy(staging);
            } else {
                blog(LOG_WARNING, "[curved fx] Could not create staging surface for contour capture");
            }
        }
        c->space=space;
        c->processed=true;
    }
    draw(c,w,h);
}
void video_tick(void *data,float seconds){UNUSED_PARAMETER(seconds);((CurvedDisplayFilter*)data)->processed=false;}
obs_source_info info={};
}
MODULE_EXPORT const char *obs_module_description(void){return "Curved FX - cylindrical display curvature filter for OBS Studio";}
bool obs_module_load(void){
    info.id="curved_display_fx_filter";info.type=OBS_SOURCE_TYPE_FILTER;info.output_flags=OBS_SOURCE_VIDEO|OBS_SOURCE_SRGB;
    info.get_name=filter_name;info.create=create;info.destroy=destroy;info.get_properties=properties;info.get_defaults=defaults;info.update=update;info.video_render=video_render;info.video_tick=video_tick;
    obs_register_source(&info);blog(LOG_INFO,"[curved fx] loaded version %s",PLUGIN_BUILD_VERSION);return true;
}
