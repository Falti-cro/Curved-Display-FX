#include "curved-display-overlay.hpp"
#include <QApplication>
#include <QMouseEvent>
#include <QPlatformSurfaceEvent>
#include <qt-display.hpp>
#include <graphics/vec2.h>
#include <string>
#include <QCoreApplication>
#include <algorithm>
#include <cmath>
#include <vector>
CurvedDisplayOverlay::CurvedDisplayOverlay(obs_source_t *filter,QObject *parent):QObject(parent){
 filterSource=obs_source_get_weak_source(filter);
 timer.setInterval(250);
 connect(&timer,&QTimer::timeout,this,[this]{scan();});
 timer.start();
}
CurvedDisplayOverlay::~CurvedDisplayOverlay(){timer.stop();detach();if(filterSource)obs_weak_source_release(filterSource);}
void CurvedDisplayOverlay::detach(){
 if(displayWidget)displayWidget->removeEventFilter(this);
 if(displayWindow)displayWindow->removeEventFilter(this);
 if(displayHandle)obs_display_remove_draw_callback(displayHandle,draw,this);
 displayWidget=nullptr;displayWindow=nullptr;displayHandle=nullptr;filtersWindow=nullptr;
}
void CurvedDisplayOverlay::scan(){
 obs_source_t *filter=filterSource?obs_weak_source_get_source(filterSource):nullptr;
 if(!filter)return;
 obs_source_t *parent=obs_filter_get_parent(filter);
 if(!parent){obs_source_release(filter);return;}
 const QString title=QString::fromUtf8(obs_source_get_name(parent));
 QWidget *window=nullptr;
 for(QWidget *w:QApplication::topLevelWidgets())if(w->isVisible()&&QString::fromLatin1(w->metaObject()->className())=="OBSBasicFilters"&&w->windowTitle().contains(title)){window=w;break;}
 QWidget *display=nullptr;
 if(window)for(QWidget *w:window->findChildren<QWidget*>())if(QString::fromLatin1(w->metaObject()->className())=="OBSQTDisplay"){display=w;break;}
 if(display!=displayWidget||window!=filtersWindow){
  detach();filtersWindow=window;displayWidget=display;
  if(displayWidget){displayWidget->setMouseTracking(true);displayWidget->installEventFilter(this);displayWindow=displayWidget->windowHandle();if(displayWindow)displayWindow->installEventFilter(this);auto *d=static_cast<OBSQTDisplay*>(displayWidget.data());displayHandle=d->GetDisplay();if(displayHandle)obs_display_add_draw_callback(displayHandle,draw,this);}
 }
 obs_source_release(parent);obs_source_release(filter);
}
bool CurvedDisplayOverlay::eventFilter(QObject *watched,QEvent *event){
 if(watched==displayWindow&&event->type()==QEvent::PlatformSurface){auto *e=static_cast<QPlatformSurfaceEvent*>(event);if(e->surfaceEventType()==QPlatformSurfaceEvent::SurfaceAboutToBeDestroyed){detach();return false;}}
 if(watched!=displayWidget)return QObject::eventFilter(watched,event);
 obs_source_t *filter=filterSource?obs_weak_source_get_source(filterSource):nullptr;if(!filter)return false;
 obs_data_t *s=obs_source_get_settings(filter);bool capture=obs_data_get_bool(s,"capture_contour");obs_data_release(s);
 if(!capture){obs_source_release(filter);return QObject::eventFilter(watched,event);}
 if(event->type()==QEvent::MouseButtonPress){
  auto *m=static_cast<QMouseEvent*>(event);
  if(m->button()==Qt::RightButton){s=obs_source_get_settings(filter);obs_data_set_bool(s,"capture_contour",false);obs_source_update(filter,s);obs_data_release(s);obs_source_release(filter);m->accept();return true;}
  if(m->button()==Qt::LeftButton){
   const double dpr=displayWidget->devicePixelRatioF();const double px=m->position().x()*dpr,py=m->position().y()*dpr;const double dw=std::max(1.0,displayWidget->width()*dpr),dh=std::max(1.0,displayWidget->height()*dpr);obs_source_t *parent=obs_filter_get_parent(filter);const double sw=parent?obs_source_get_base_width(parent):dw,sh=parent?obs_source_get_base_height(parent):dh;const double fit=std::min(dw/std::max(1.0,sw),dh/std::max(1.0,sh));const double rw=sw*fit,rh=sh*fit,ox=(dw-rw)*0.5,oy=(dh-rh)*0.5;const double x=std::clamp((px-ox)/std::max(1.0,rw),0.0,1.0);const double y=std::clamp((py-oy)/std::max(1.0,rh),0.0,1.0);if(parent)obs_source_release(parent);
   s=obs_source_get_settings(filter);int n=(int)obs_data_get_int(s,"contour_count");if(n<128){const std::string kx="contour_"+std::to_string(n)+"_x",ky="contour_"+std::to_string(n)+"_y";obs_data_set_double(s,kx.c_str(),x);obs_data_set_double(s,ky.c_str(),y);obs_data_set_int(s,"contour_count",n+1);obs_source_update(filter,s);}obs_data_release(s);obs_source_release(filter);m->accept();return true;
  }
 }
 obs_source_release(filter);return QObject::eventFilter(watched,event);
}
void CurvedDisplayOverlay::draw(void *data,uint32_t w,uint32_t h){static_cast<CurvedDisplayOverlay*>(data)->drawContour(w,h);}
void CurvedDisplayOverlay::drawContour(uint32_t w,uint32_t h){
 obs_source_t *f=filterSource?obs_weak_source_get_source(filterSource):nullptr;if(!f)return;
 obs_data_t *s=obs_source_get_settings(f);int n=(int)obs_data_get_int(s,"contour_count");n=std::clamp(n,0,128);
 std::vector<vec2> p;obs_source_t *parent=obs_filter_get_parent(f);double sw=parent?obs_source_get_base_width(parent):w,sh=parent?obs_source_get_base_height(parent):h;double fit=std::min((double)w/std::max(1.0,sw),(double)h/std::max(1.0,sh));double rw=sw*fit,rh=sh*fit,ox=(w-rw)*0.5,oy=(h-rh)*0.5;for(int i=0;i<n;i++){std::string x="contour_"+std::to_string(i)+"_x",y="contour_"+std::to_string(i)+"_y";vec2 v;v.x=(float)(ox+obs_data_get_double(s,x.c_str())*rw);v.y=(float)(oy+obs_data_get_double(s,y.c_str())*rh);p.push_back(v);}if(parent)obs_source_release(parent);
 bool capture=obs_data_get_bool(s,"capture_contour");obs_data_release(s);obs_source_release(f);
 gs_effect_t *e=obs_get_base_effect(OBS_EFFECT_SOLID);if(!e||p.empty())return;gs_eparam_t *cp=gs_effect_get_param_by_name(e,"color");if(!cp)return;
 gs_viewport_push();gs_projection_push();gs_matrix_push();gs_set_viewport(0,0,(int)w,(int)h);gs_ortho(0,(float)w,0,(float)h,-100,100);
 auto color=[&](float r,float g,float b){struct vec4 c;vec4_set(&c,r,g,b,1);gs_effect_set_vec4(cp,&c);};
 while(gs_effect_loop(e,"Solid")){
  gs_render_start(true);color(1.0f,0.82f,0.05f);
  for(size_t i=1;i<p.size();++i){gs_vertex2f(p[i-1].x,p[i-1].y);gs_vertex2f(p[i].x,p[i].y);}
  if(!capture&&p.size()>2){gs_vertex2f(p.back().x,p.back().y);gs_vertex2f(p.front().x,p.front().y);}
  gs_render_stop(GS_LINES);
  gs_render_start(true);for(auto &v:p){gs_vertex2f(v.x-5,v.y-5);gs_vertex2f(v.x+5,v.y-5);gs_vertex2f(v.x+5,v.y+5);gs_vertex2f(v.x-5,v.y-5);gs_vertex2f(v.x+5,v.y+5);gs_vertex2f(v.x-5,v.y+5);}gs_render_stop(GS_TRIS);
 }
 gs_matrix_pop();gs_projection_pop();gs_viewport_pop();
}
