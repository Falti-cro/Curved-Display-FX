#include "pinfx-preview-overlay.hpp"

#include <obs-module.h>
#include <obs.h>

#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace {
constexpr int kPollIntervalMs = 150;
constexpr const char *kFilterId = "3d_pinfx_filter";
constexpr const char *kFilterName = "3D PinFX";

struct Corner { double x, y; };
using Corners = std::array<Corner, 4>;

Corners readCorners(obs_source_t *filter)
{
    Corners c{{{0,0},{1,0},{1,1},{0,1}}};
    obs_data_t *s = obs_source_get_settings(filter);
    const char *keys[4][2]={{"corner_tl_x","corner_tl_y"},{"corner_tr_x","corner_tr_y"},
                            {"corner_br_x","corner_br_y"},{"corner_bl_x","corner_bl_y"}};
    for(int i=0;i<4;i++){ c[i].x=obs_data_get_double(s,keys[i][0]); c[i].y=obs_data_get_double(s,keys[i][1]); }
    obs_data_release(s);
    return c;
}
void writeCorners(obs_source_t *filter,const Corners &c)
{
    obs_data_t *s=obs_source_get_settings(filter);
    const char *keys[4][2]={{"corner_tl_x","corner_tl_y"},{"corner_tr_x","corner_tr_y"},
                            {"corner_br_x","corner_br_y"},{"corner_bl_x","corner_bl_y"}};
    for(int i=0;i<4;i++){obs_data_set_double(s,keys[i][0],c[i].x);obs_data_set_double(s,keys[i][1],c[i].y);}
    obs_source_update(filter,s);
    obs_data_release(s);
}

class PreviewHandles final : public QWidget {
public:
    PreviewHandles(obs_source_t *filter, obs_source_t *source, QWidget *parent)
        : QWidget(parent), filter_(obs_source_get_ref(filter)), source_(obs_source_get_ref(source)),
          corners_(readCorners(filter))
    {
        setAttribute(Qt::WA_TransparentForMouseEvents,false);
        setAttribute(Qt::WA_NoSystemBackground,true);
        setAttribute(Qt::WA_TranslucentBackground,true);
        setMouseTracking(true);
        setCursor(Qt::CrossCursor);
        blog(LOG_INFO,"[3D PinFX][EDITOR] handle widget created filter='%s' source='%s' parentClass='%s'",
             obs_source_get_name(filter_),obs_source_get_name(source_),parent?parent->metaObject()->className():"(null)");
    }
    ~PreviewHandles() override {
        if(filter_) obs_source_release(filter_);
        if(source_) obs_source_release(source_);
    }
    void refresh() { corners_=readCorners(filter_); update(); }
protected:
    QRectF imageRect() const {
        const double sw=std::max(1u,obs_source_get_width(source_));
        const double sh=std::max(1u,obs_source_get_height(source_));
        const double scale=std::min(width()/sw,height()/sh);
        const double w=sw*scale,h=sh*scale;
        return QRectF((width()-w)*0.5,(height()-h)*0.5,w,h);
    }
    void paintEvent(QPaintEvent *) override {
        QPainter p(this); p.setRenderHint(QPainter::Antialiasing,true);
        const QRectF r=imageRect();
        QPointF pts[4];
        for(int i=0;i<4;i++) pts[i]={r.left()+corners_[i].x*r.width(),r.top()+corners_[i].y*r.height()};
        p.setPen(QPen(QColor(255,205,35),2.0));
        for(int i=0;i<4;i++) p.drawLine(pts[i],pts[(i+1)%4]);
        for(auto &pt:pts){p.setPen(QPen(QColor(30,30,30),1));p.setBrush(QColor(255,205,35));p.drawEllipse(pt,6.5,6.5);}
    }
    void mousePressEvent(QMouseEvent *e) override {
        if(e->button()!=Qt::LeftButton)return;
        const QRectF r=imageRect(); double best=17*17; int hit=-1;
        for(int i=0;i<4;i++){QPointF p(r.left()+corners_[i].x*r.width(),r.top()+corners_[i].y*r.height());
            const double dx=p.x()-e->position().x(),dy=p.y()-e->position().y(),d=dx*dx+dy*dy;
            if(d<best){best=d;hit=i;}}
        dragging_=hit;
        if(hit>=0){
            blog(LOG_INFO,"[3D PinFX][EDITOR] drag-start corner=%d at=(%.1f,%.1f) imageRect=(%.1f,%.1f %.1fx%.1f)",
                 hit,e->position().x(),e->position().y(),r.x(),r.y(),r.width(),r.height());
            e->accept();
        }else e->ignore();
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if(dragging_<0)return;
        const QRectF r=imageRect();
        corners_[dragging_].x=std::clamp((e->position().x()-r.left())/r.width(),0.0,1.0);
        corners_[dragging_].y=std::clamp((e->position().y()-r.top())/r.height(),0.0,1.0);
        writeCorners(filter_,corners_); update();
        blog(LOG_DEBUG,"[3D PinFX][EDITOR] drag corner=%d normalized=(%.5f,%.5f)",
             dragging_,corners_[dragging_].x,corners_[dragging_].y);
        e->accept();
    }
    void mouseReleaseEvent(QMouseEvent *e) override {
        if(e->button()==Qt::LeftButton && dragging_>=0){
            blog(LOG_INFO,"[3D PinFX][EDITOR] drag-end corner=%d normalized=(%.5f,%.5f)",
                 dragging_,corners_[dragging_].x,corners_[dragging_].y);
            dragging_=-1;e->accept();return;
        } e->ignore();
    }
private:
    obs_source_t *filter_=nullptr,*source_=nullptr;
    Corners corners_{};
    int dragging_=-1;
};
}

PinFXPreviewOverlay::PinFXPreviewOverlay(QObject *parent):QObject(parent){
    scanTimer.setInterval(kPollIntervalMs);
    connect(&scanTimer,&QTimer::timeout,this,[this]{tick();});
}
PinFXPreviewOverlay::~PinFXPreviewOverlay(){
    scanTimer.stop();
    if(overlay) delete overlay;
    if(filterSource)obs_source_release(filterSource);
    if(targetSource)obs_source_release(targetSource);
}
void PinFXPreviewOverlay::start(){tick();scanTimer.start();}
void PinFXPreviewOverlay::setEditTarget(obs_source *source,bool enabled){
    if(targetSource!=source){
        if(targetSource)obs_source_release(targetSource);
        targetSource=source?obs_source_get_ref(source):nullptr;
        if(filterSource)obs_source_release(filterSource);
        filterSource=nullptr;
        if(overlay){delete overlay;overlay=nullptr;}
    }
    editMode=enabled;tick();
}
void PinFXPreviewOverlay::clearEditTarget(obs_source *source){if(targetSource==source)setEditTarget(nullptr,false);}
void PinFXPreviewOverlay::tick(){
    if(!editMode||!targetSource){if(overlay)overlay->hide();return;}
    const QString name=QString::fromUtf8(obs_source_get_name(targetSource));
    QWidget *win=nullptr;
    for(QWidget *w:QApplication::topLevelWidgets()){
        if(w->isVisible() && QString::fromLatin1(w->metaObject()->className())=="OBSBasicFilters"
           && w->windowTitle().contains(name,Qt::CaseSensitive)){win=w;break;}
    }
    filtersWindow=win;
    if(!win){if(overlay)overlay->hide();return;}
    obs_source_t *f=obs_source_get_filter_by_name(targetSource,kFilterName);
    if(!f)return;
    if(std::strcmp(obs_source_get_id(f),kFilterId)!=0){obs_source_release(f);return;}
    if(filterSource!=f){
        if(filterSource)obs_source_release(filterSource);
        filterSource=obs_source_get_ref(f);
        if(overlay){delete overlay;overlay=nullptr;}
    }
    QWidget *display=nullptr;
    for(QWidget *w:win->findChildren<QWidget*>()){
        if(QString::fromLatin1(w->metaObject()->className())=="OBSQTDisplay"){display=w;break;}
    }
    previewDisplay=display;
    if(display){
        static QWidget *lastDisplay=nullptr;
        if(lastDisplay!=display){
            lastDisplay=display;
            blog(LOG_INFO,"[3D PinFX][EDITOR] OBSQTDisplay found class=%s size=%dx%d source=%s filter=%s",
                 display->metaObject()->className(),display->width(),display->height(),
                 obs_source_get_name(targetSource),obs_source_get_name(filterSource));
        }
        if(!overlay){
            overlay=new PreviewHandles(filterSource,targetSource,display);
            overlay->setGeometry(display->rect());
            overlay->show(); overlay->raise();
        }else{
            overlay->setParent(display);
            overlay->setGeometry(display->rect());
            static_cast<PreviewHandles*>(overlay.data())->refresh();
            overlay->show(); overlay->raise();
        }
    }
    obs_source_release(f);
}
