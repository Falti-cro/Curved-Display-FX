#include "pinfx-preview-overlay.hpp"
#include <obs-module.h>
#include <obs.h>
#include <obs-frontend-api.h>
#include <QApplication>
#include <QMouseEvent>
#include <QPainter>
#include <QPaintEvent>
#include <QRegion>
#include <QWidget>
#include <algorithm>
#include <array>
#include <cstring>
#include <functional>
#include <utility>
namespace {
constexpr int kHandleDiameter = 16;
constexpr int kHandleWidgetSize = 24;
constexpr int kPollIntervalMs = 100;
constexpr double kLineWidth = 1.5;
constexpr const char *kFilterId = "3d_pinfx_filter";
QRect canvasRectFor(QWidget *preview)
{
 if (!preview) return {};
 obs_video_info vi{};
 if (!obs_get_video_info(&vi) || !vi.base_width || !vi.base_height)
  return preview->rect();
 const double scale = std::min(double(preview->width()) / vi.base_width,
                                double(preview->height()) / vi.base_height);
 const int w = qRound(vi.base_width * scale);
 const int h = qRound(vi.base_height * scale);
 return QRect((preview->width()-w)/2, (preview->height()-h)/2, w, h);
}
QPoint cornerPixel(const std::array<QPointF,4> &p, int i, const QRect &r)
{
 return QPoint(r.left()+qRound(p[i].x()*r.width()),
               r.top()+qRound(p[i].y()*r.height()));
}
struct SelectionCheck {
 obs_source_t *target;
 bool selected=false;
 bool verbose=false;
};
bool checkSelected(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
 auto *c=static_cast<SelectionCheck*>(param);
 obs_source_t *itemSource=obs_sceneitem_get_source(item);
 const bool selected=obs_sceneitem_selected(item);
 if(c->verbose)
  blog(LOG_INFO,"[3d-pinfx] SCENE ITEM source='%s' ptr=%p selected=%s target_match=%s",
       itemSource?obs_source_get_name(itemSource):"(null)",itemSource,
       selected?"true":"false",itemSource==c->target?"true":"false");
 if (selected && itemSource==c->target) {
  c->selected=true; return false;
 }
 return true;
}
bool targetIsSelected(obs_source_t *target)
{
 static obs_source_t *lastScene=nullptr;
 static obs_source_t *lastTarget=nullptr;
 static bool lastResult=false;
 static bool haveLast=false;
 if (!target) return false;
 const bool studioMode=obs_frontend_preview_program_mode_active();
 obs_source_t *sceneSource=studioMode
  ? obs_frontend_get_current_preview_scene() : obs_frontend_get_current_scene();
 if (!sceneSource) {
  if(!haveLast||lastResult||lastTarget!=target)
   blog(LOG_WARNING,"[3d-pinfx] SELECTION: no scene returned (studio_mode=%s target='%s')",
        studioMode?"true":"false",obs_source_get_name(target));
  lastScene=nullptr;lastTarget=target;lastResult=false;haveLast=true;
  return false;
 }
 obs_scene_t *scene=obs_scene_from_source(sceneSource);
 const bool changed=!haveLast||lastScene!=sceneSource||lastTarget!=target;
 if(changed)
  blog(LOG_INFO,"[3d-pinfx] SELECTION CHECK scene='%s' scene_ptr=%p studio_mode=%s target='%s' target_ptr=%p",
       obs_source_get_name(sceneSource),sceneSource,studioMode?"true":"false",
       obs_source_get_name(target),target);
 SelectionCheck c{target,false,changed};
 if(scene) obs_scene_enum_items(scene,checkSelected,&c);
 else if(changed)
  blog(LOG_WARNING,"[3d-pinfx] SELECTION: current scene source is not an OBS scene");
 if(!haveLast||c.selected!=lastResult||changed)
  blog(LOG_INFO,"[3d-pinfx] SELECTION RESULT target='%s' selected=%s scene='%s'",
       obs_source_get_name(target),c.selected?"true":"false",obs_source_get_name(sceneSource));
 lastScene=sceneSource;lastTarget=target;lastResult=c.selected;haveLast=true;
 obs_source_release(sceneSource);
 return c.selected;
}
bool filterIsEnabled(obs_source_t *source)
{
 static obs_source_t *lastSource=nullptr;
 static int lastState=-1;
 if (!source) return false;
 obs_source_t *f=obs_source_get_filter_by_name(source,"3D PinFX");
 const bool exists=f!=nullptr;
 const bool enabled=exists&&obs_source_enabled(f);
 const char *id=exists?obs_source_get_id(f):"(missing)";
 const bool valid=enabled&&std::strcmp(id,kFilterId)==0;
 const int state=!exists?0:(!enabled?1:(valid?2:3));
 if(source!=lastSource||state!=lastState){
  blog(LOG_INFO,"[3d-pinfx] FILTER STATE parent='%s' filter_found=%s enabled=%s id='%s' valid=%s",
       obs_source_get_name(source),exists?"true":"false",enabled?"true":"false",
       id,valid?"true":"false");
  lastSource=source;lastState=state;
 }
 if(f)obs_source_release(f);
 return valid;
}
class DrawingOverlay final : public QWidget {
public:
 DrawingOverlay(QWidget *parent,std::array<QPointF,4> *p,QWidget *canvas)
  : QWidget(parent),points(p),preview(canvas)
 {
  setObjectName(QStringLiteral("PinFXDrawingOverlay"));
  setAttribute(Qt::WA_TranslucentBackground);
  setAttribute(Qt::WA_TransparentForMouseEvents);
  setAutoFillBackground(false);
 }
 void paintEvent(QPaintEvent *) override
 {
  static bool firstPaintLogged=false;
  if (!points || !preview) {
   if(!firstPaintLogged)blog(LOG_WARNING,"[3d-pinfx] PAINT skipped: points or preview pointer is null");
   return;
  }
  const QRect area=canvasRectFor(preview);
  if(!firstPaintLogged){
   blog(LOG_INFO,"[3d-pinfx] PAINT first call overlay=%p preview=%p overlay_size=%dx%d canvas_rect=%d,%d %dx%d",
        this,preview.data(),width(),height(),area.x(),area.y(),area.width(),area.height());
   firstPaintLogged=true;
  }
  if (area.isEmpty()) {
   blog(LOG_WARNING,"[3d-pinfx] PAINT skipped: calculated canvas rectangle is empty");
   return;
  }
  QPainter painter(this);
  painter.setCompositionMode(QPainter::CompositionMode_Source);
  painter.fillRect(rect(),Qt::transparent);
  painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
  painter.setRenderHint(QPainter::Antialiasing);
  painter.setPen(QPen(QColor(255,235,0,250),kLineWidth));
  for(int i=0;i<4;++i)
   painter.drawLine(cornerPixel(*points,i,area),cornerPixel(*points,(i+1)%4,area));
 }
private:
 std::array<QPointF,4> *points=nullptr;
 QPointer<QWidget> preview;
};
class CornerHandle final : public QWidget {
public:
 CornerHandle(QWidget *parent,std::array<QPointF,4> *p,QWidget *canvas,
             int corner,std::function<void()> changed)
  : QWidget(parent),points(p),preview(canvas),index(corner),onChanged(std::move(changed))
 {
  setFixedSize(kHandleWidgetSize,kHandleWidgetSize);
  setAttribute(Qt::WA_TranslucentBackground);
  setAutoFillBackground(false);
  setCursor(Qt::SizeAllCursor);
  setObjectName(QStringLiteral("PinFXCornerHandle%1").arg(index+1));
  setMask(QRegion(rect(),QRegion::Ellipse));
  updatePosition();
 }
 void updatePosition()
 {
  if(!points||!preview)return;
  QPoint c=cornerPixel(*points,index,canvasRectFor(preview));
  move(c.x()-width()/2,c.y()-height()/2); update();
 }
 void paintEvent(QPaintEvent *) override
 {
  QPainter p(this);
  p.setCompositionMode(QPainter::CompositionMode_Source);
  p.fillRect(rect(),Qt::transparent);
  p.setCompositionMode(QPainter::CompositionMode_SourceOver);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(QColor(55,45,0),1));
  p.setBrush(QColor(255,235,0,255));
  const int inset=(kHandleWidgetSize-kHandleDiameter)/2;
  p.drawEllipse(rect().adjusted(inset,inset,-inset,-inset));
 }
 void mousePressEvent(QMouseEvent *e) override
 {
  if(e->button()!=Qt::LeftButton){e->ignore();return;}
  dragging=true; grabMouse(); e->accept();
 }
 void mouseMoveEvent(QMouseEvent *e) override
 {
  if(!dragging||!points||!preview)return;
  QRect area=canvasRectFor(preview);
  QPoint pos=preview->mapFromGlobal(e->globalPosition().toPoint());
  (*points)[index]=QPointF(
   std::clamp(double(pos.x()-area.left())/std::max(1,area.width()),0.0,1.0),
   std::clamp(double(pos.y()-area.top())/std::max(1,area.height()),0.0,1.0));
  updatePosition(); if(onChanged)onChanged(); e->accept();
 }
 void mouseReleaseEvent(QMouseEvent *e) override
 {
  if(!dragging||e->button()!=Qt::LeftButton)return;
  dragging=false; releaseMouse(); e->accept();
 }
private:
 std::array<QPointF,4> *points=nullptr;
 QPointer<QWidget> preview;
 int index=0;
 bool dragging=false;
 std::function<void()> onChanged;
};
}
PinFXPreviewOverlay::PinFXPreviewOverlay(QObject *parent)
 : QObject(parent),points{QPointF(0,0),QPointF(1,0),QPointF(1,1),QPointF(0,1)}
{
 scanTimer.setInterval(kPollIntervalMs);
 connect(&scanTimer,&QTimer::timeout,this,[this]{tick();});
}
PinFXPreviewOverlay::~PinFXPreviewOverlay()
{
 scanTimer.stop(); setEditTarget(nullptr,false);
 for(auto &h:handles)if(h)delete h.data();
 if(overlay)delete overlay.data();
 blog(LOG_INFO,"[3d-pinfx] Preview overlay controller stopped");
}
void PinFXPreviewOverlay::start()
{
 blog(LOG_INFO,"[3d-pinfx] Starting preview/edit-mode monitor");
 tick(); scanTimer.start();
}
void PinFXPreviewOverlay::setEditTarget(obs_source_t *source,bool enabled)
{
 const bool targetChanged=targetSource!=source;
 blog(LOG_INFO,"[3d-pinfx] EDIT TARGET source='%s' ptr=%p edit_mode=%s target_changed=%s",
      source?obs_source_get_name(source):"(null)",source,enabled?"true":"false",
      targetChanged?"true":"false");
 if(targetChanged){
  if(targetSource)obs_source_release(targetSource);
  targetSource=source?obs_source_get_ref(source):nullptr;
  points={QPointF(0,0),QPointF(1,0),QPointF(1,1),QPointF(0,1)};
 }
 editMode=enabled;
 updateVisibility();
}
void PinFXPreviewOverlay::clearEditTarget(obs_source_t *source)
{
 if(targetSource==source)setEditTarget(nullptr,false);
}
void PinFXPreviewOverlay::tick()
{
 findPreview();
 const bool selected=targetSource&&targetIsSelected(targetSource);
 const bool filterEnabled=targetSource&&filterIsEnabled(targetSource);
 const bool nextTargetSelected=selected&&filterEnabled;
 static bool haveLast=false;
 static bool lastTargetSelected=false;
 if(!haveLast||nextTargetSelected!=lastTargetSelected){
  blog(LOG_INFO,"[3d-pinfx] TICK target='%s' edit_mode=%s scene_selected=%s filter_enabled=%s => targetSelected=%s",
       targetSource?obs_source_get_name(targetSource):"(null)",
       editMode?"true":"false",selected?"true":"false",filterEnabled?"true":"false",
       nextTargetSelected?"true":"false");
  haveLast=true;lastTargetSelected=nextTargetSelected;
 }
 targetSelected=nextTargetSelected;
 updateVisibility();
}
void PinFXPreviewOverlay::findPreview()
{
 if(preview && preview->isVisible())return;
 static bool noPreviewLogged=false;
 for(QWidget *window:QApplication::topLevelWidgets()){
  const auto widgets=window->findChildren<QWidget*>();
  for(QWidget *w:widgets){
   if(QString::fromLatin1(w->metaObject()->className())!="OBSBasicPreview")continue;
   if(!w->isVisible()||w->width()<=100||w->height()<=100)continue;
   preview=w; w->installEventFilter(this); createOverlay();
   noPreviewLogged=false;
   blog(LOG_INFO,"[3d-pinfx] Visible OBS preview found: widget=%p parent=%p size=%dx%d geometry=%d,%d %dx%d",
        w,w->parentWidget(),w->width(),w->height(),w->x(),w->y(),w->width(),w->height());
   return;
  }
 }
 if(!noPreviewLogged){
  blog(LOG_WARNING,"[3d-pinfx] PREVIEW SEARCH: no visible OBSBasicPreview widget found");
  noPreviewLogged=true;
 }
}
void PinFXPreviewOverlay::createOverlay()
{
 if(!preview||overlay){
  blog(LOG_WARNING,"[3d-pinfx] OVERLAY CREATE skipped preview=%p overlay=%p",preview.data(),overlay.data());
  return;
 }
 overlay=new DrawingOverlay(preview,&points,preview);
 overlay->setGeometry(preview->rect()); overlay->hide();
 blog(LOG_INFO,"[3d-pinfx] OVERLAY CREATED widget=%p parent=%p geometry=%d,%d %dx%d",
      overlay.data(),overlay->parentWidget(),overlay->x(),overlay->y(),overlay->width(),overlay->height());
 for(int i=0;i<4;++i){
  auto *h=new CornerHandle(preview,&points,preview,i,[this]{
   if(overlay)overlay->update();
   for(auto &item:handles)if(item)
    static_cast<CornerHandle*>(item.data())->updatePosition();
  });
  handles[i]=h; h->hide();
  blog(LOG_INFO,"[3d-pinfx] HANDLE CREATED index=%d widget=%p geometry=%d,%d %dx%d",
       i+1,h,h->x(),h->y(),h->width(),h->height());
 }
}
void PinFXPreviewOverlay::updateOverlayGeometry()
{
 if(!preview||!overlay)return;
 overlay->setGeometry(preview->rect());
 for(auto &h:handles)if(h)static_cast<CornerHandle*>(h.data())->updatePosition();
 overlay->update();
}
void PinFXPreviewOverlay::updateVisibility()
{
 const bool previewVisible=preview&&preview->isVisible();
 const bool show=previewVisible&&editMode&&targetSource&&targetSelected;
 static bool haveLastVisibility=false;
 static bool lastShow=false;
 if(!haveLastVisibility||show!=lastShow){
  blog(LOG_INFO,"[3d-pinfx] VISIBILITY show=%s preview=%s preview_visible=%s edit_mode=%s target=%s target_selected=%s overlay=%p",
       show?"true":"false",preview?"present":"null",previewVisible?"true":"false",
       editMode?"true":"false",targetSource?"present":"null",targetSelected?"true":"false",
       overlay.data());
  haveLastVisibility=true;lastShow=show;
 }
 if(overlay){overlay->setVisible(show);if(show)overlay->raise();}
 for(auto &h:handles)if(h){h->setVisible(show);if(show)h->raise();}
}
bool PinFXPreviewOverlay::eventFilter(QObject *watched,QEvent *event)
{
 if(watched==preview&&(event->type()==QEvent::Resize||event->type()==QEvent::Show||
    event->type()==QEvent::Move)){
  blog(LOG_INFO,"[3d-pinfx] PREVIEW EVENT type=%d size=%dx%d",int(event->type()),preview?preview->width():0,preview?preview->height():0);
  updateOverlayGeometry();updateVisibility();
 }
 return QObject::eventFilter(watched,event);
}
