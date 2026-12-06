#include <obs-module.h>
#include <obs.h>
#include <obs-source.h>
#include <obs-properties.h>
#include <obs-frontend-api.h>
#include <QApplication>
#include <QCoreApplication>
#include <QMetaObject>
#include <atomic>
#include <array>
#include <algorithm>
#include <cmath>
#include "pinfx-preview-overlay.hpp"

OBS_DECLARE_MODULE()
#ifndef PLUGIN_BUILD_VERSION
#define PLUGIN_BUILD_VERSION "development"
#endif

namespace {
struct PinFXFilter {
    obs_source_t *filterSource=nullptr;
    gs_texrender_t *render=nullptr;
    std::atomic_bool editMode{false};
    std::atomic<obs_source_t*> lastParent{nullptr};
    std::atomic_bool lastEditMode{false};
    std::atomic_bool stateSent{false};
    std::array<float,8> corners{{0,0,1,0,1,1,0,1}};
    float zoom=1.0f;
};
PinFXPreviewOverlay *previewOverlay=nullptr;
const char *pinfx_filter_name(void*){return "3D PinFX";}
void queue_overlay_target(obs_source_t *parent,bool enabled,bool clear){
    obs_source_t *ref=parent?obs_source_get_ref(parent):nullptr;
    QCoreApplication *app=QCoreApplication::instance();
    if(!app){if(ref)obs_source_release(ref);return;}
    const bool ok=QMetaObject::invokeMethod(app,[ref,enabled,clear]{
        if(previewOverlay&&ref){if(clear)previewOverlay->clearEditTarget(ref);else previewOverlay->setEditTarget(ref,enabled);}
        if(ref)obs_source_release(ref);
    },Qt::QueuedConnection);
    if(!ok&&ref)obs_source_release(ref);
}
void load_transform(PinFXFilter *c,obs_data_t *s){
    const char *keys[4][2]={{"corner_tl_x","corner_tl_y"},{"corner_tr_x","corner_tr_y"},
                            {"corner_br_x","corner_br_y"},{"corner_bl_x","corner_bl_y"}};
    for(int i=0;i<4;i++){c->corners[i*2]=(float)obs_data_get_double(s,keys[i][0]);c->corners[i*2+1]=(float)obs_data_get_double(s,keys[i][1]);}
    c->zoom=(float)obs_data_get_double(s,"zoom");
}
void *pinfx_filter_create(obs_data_t *s,obs_source_t *source){
    auto*c=new PinFXFilter;c->filterSource=obs_source_get_ref(source);c->editMode=obs_data_get_bool(s,"edit_mode");load_transform(c,s);return c;
}
void pinfx_filter_destroy(void *data){
    auto*c=static_cast<PinFXFilter*>(data);
    if(c->render){obs_enter_graphics();gs_texrender_destroy(c->render);obs_leave_graphics();}
    if(c->filterSource)obs_source_release(c->filterSource);delete c;
}
void pinfx_filter_remove(void*,obs_source_t *parent){if(parent)queue_overlay_target(parent,false,true);}
obs_properties_t *pinfx_filter_properties(void*){
    obs_properties_t*p=obs_properties_create();
    obs_properties_add_bool(p,"edit_mode","Show Corner Pin Handles");
    obs_properties_add_float_slider(p,"zoom","Zoom",0.1,4.0,0.01);
    return p;
}
void pinfx_filter_defaults(obs_data_t*s){
    obs_data_set_default_bool(s,"edit_mode",false);obs_data_set_default_double(s,"zoom",1.0);
    obs_data_set_default_double(s,"corner_tl_x",0);obs_data_set_default_double(s,"corner_tl_y",0);
    obs_data_set_default_double(s,"corner_tr_x",1);obs_data_set_default_double(s,"corner_tr_y",0);
    obs_data_set_default_double(s,"corner_br_x",1);obs_data_set_default_double(s,"corner_br_y",1);
    obs_data_set_default_double(s,"corner_bl_x",0);obs_data_set_default_double(s,"corner_bl_y",1);
}
void pinfx_filter_update(void*data,obs_data_t*s){
    auto*c=static_cast<PinFXFilter*>(data);c->editMode=obs_data_get_bool(s,"edit_mode");load_transform(c,s);
}
struct P2{float x,y;};
P2 bilerp(const std::array<float,8>&q,float u,float v){
    const float a=(1-u)*(1-v),b=u*(1-v),c=u*v,d=(1-u)*v;
    return {q[0]*a+q[2]*b+q[4]*c+q[6]*d,q[1]*a+q[3]*b+q[5]*c+q[7]*d};
}
void vertex(float x,float y,float u,float v){gs_texcoord(u,v,0);gs_vertex2f(x,y);}
void pinfx_filter_video_render(void*data,gs_effect_t*){
    auto*c=static_cast<PinFXFilter*>(data);
    obs_source_t*parent=obs_filter_get_parent(c->filterSource);
    const bool edit=c->editMode.load();
    if(parent){
        obs_source_t*old=c->lastParent.exchange(parent);bool oldEdit=c->lastEditMode.exchange(edit);
        bool sent=c->stateSent.exchange(true);if(!sent||old!=parent||oldEdit!=edit)queue_overlay_target(parent,edit,false);
    }
    obs_source_t*target=obs_filter_get_target(c->filterSource);
    const uint32_t w=target?obs_source_get_base_width(target):0,h=target?obs_source_get_base_height(target):0;
    if(!target||!w||!h){obs_source_skip_video_filter(c->filterSource);return;}
    if(!c->render)c->render=gs_texrender_create(GS_RGBA,GS_ZS_NONE);
    gs_texrender_reset(c->render);
    if(!gs_texrender_begin(c->render,w,h)){obs_source_skip_video_filter(c->filterSource);return;}
    gs_blend_state_push();gs_reset_blend_state();struct vec4 clearColor;vec4_zero(&clearColor);gs_clear(GS_CLEAR_COLOR,&clearColor,0.0f,0);
    obs_source_video_render(target);
    gs_blend_state_pop();gs_texrender_end(c->render);
    gs_texture_t*tex=gs_texrender_get_texture(c->render);if(!tex)return;

    const float zoom=std::clamp(c->zoom,0.1f,4.0f);
    std::array<float,8> q=c->corners;
    for(int i=0;i<4;i++){q[i*2]=0.5f+(q[i*2]-0.5f)*zoom;q[i*2+1]=0.5f+(q[i*2+1]-0.5f)*zoom;}
    gs_viewport_push();gs_projection_push();gs_matrix_push();
    gs_ortho(0.0f,(float)w,0.0f,(float)h,-100.0f,100.0f);
    gs_set_viewport(0,0,(int)w,(int)h);
    gs_effect_t*effect=obs_get_base_effect(OBS_EFFECT_DEFAULT);
    gs_eparam_t*image=gs_effect_get_param_by_name(effect,"image");
    gs_effect_set_texture(image,tex);
    while(gs_effect_loop(effect,"Draw")){
        constexpr int N=32;
        gs_render_start(true);
        for(int y=0;y<N;y++)for(int x=0;x<N;x++){
            float u0=(float)x/N,u1=(float)(x+1)/N,v0=(float)y/N,v1=(float)(y+1)/N;
            P2 p00=bilerp(q,u0,v0),p10=bilerp(q,u1,v0),p11=bilerp(q,u1,v1),p01=bilerp(q,u0,v1);
            vertex(p00.x*w,p00.y*h,u0,1-v0);vertex(p10.x*w,p10.y*h,u1,1-v0);vertex(p11.x*w,p11.y*h,u1,1-v1);
            vertex(p00.x*w,p00.y*h,u0,1-v0);vertex(p11.x*w,p11.y*h,u1,1-v1);vertex(p01.x*w,p01.y*h,u0,1-v1);
        }
        gs_render_stop(GS_TRIS);
    }
    gs_matrix_pop();gs_projection_pop();gs_viewport_pop();
}
obs_source_info pinfx_filter_info={};
}
MODULE_EXPORT const char *obs_module_description(void){return "3D PinFX - perspective corner pin for OBS Studio";}
bool obs_module_load(void){
    pinfx_filter_info.id="3d_pinfx_filter";pinfx_filter_info.type=OBS_SOURCE_TYPE_FILTER;pinfx_filter_info.output_flags=OBS_SOURCE_VIDEO;
    pinfx_filter_info.get_name=pinfx_filter_name;pinfx_filter_info.create=pinfx_filter_create;pinfx_filter_info.destroy=pinfx_filter_destroy;
    pinfx_filter_info.get_properties=pinfx_filter_properties;pinfx_filter_info.get_defaults=pinfx_filter_defaults;
    pinfx_filter_info.update=pinfx_filter_update;pinfx_filter_info.video_render=pinfx_filter_video_render;pinfx_filter_info.filter_remove=pinfx_filter_remove;
    obs_register_source(&pinfx_filter_info);blog(LOG_INFO,"[3d-pinfx] Filter registered (build %s)",PLUGIN_BUILD_VERSION);
    previewOverlay=new PinFXPreviewOverlay(QApplication::instance());previewOverlay->start();return true;
}
void obs_module_unload(void){delete previewOverlay;previewOverlay=nullptr;}
