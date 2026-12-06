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
#include <cinttypes>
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
    std::atomic_uint64_t renderFrames{0};
    std::atomic_uint64_t renderFailures{0};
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
    auto*c=new PinFXFilter;
    c->filterSource=obs_source_get_ref(source);
    c->editMode=obs_data_get_bool(s,"edit_mode");
    load_transform(c,s);
    blog(LOG_INFO,"[3D PinFX][LIFECYCLE] create filter='%s' id='%s' edit=%d zoom=%.3f",
         obs_source_get_name(source),obs_source_get_id(source),(int)c->editMode.load(),c->zoom);
    return c;
}
void pinfx_filter_destroy(void *data){
    auto*c=static_cast<PinFXFilter*>(data);
    if(c->render){obs_enter_graphics();gs_texrender_destroy(c->render);obs_leave_graphics();}
    blog(LOG_INFO,"[3D PinFX][LIFECYCLE] destroy filter='%s' frames=%" PRIu64 " failures=%" PRIu64,
         c->filterSource?obs_source_get_name(c->filterSource):"(null)",
         c->renderFrames.load(),c->renderFailures.load());
    if(c->filterSource)obs_source_release(c->filterSource);
    delete c;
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
    auto*c=static_cast<PinFXFilter*>(data);
    c->editMode=obs_data_get_bool(s,"edit_mode");
    load_transform(c,s);
    blog(LOG_INFO,"[3D PinFX][SETTINGS] edit=%d zoom=%.3f TL=(%.4f,%.4f) TR=(%.4f,%.4f) BR=(%.4f,%.4f) BL=(%.4f,%.4f)",
         (int)c->editMode.load(),c->zoom,c->corners[0],c->corners[1],c->corners[2],c->corners[3],
         c->corners[4],c->corners[5],c->corners[6],c->corners[7]);
}

struct Point { double x,y; };
bool solveHomography(const std::array<float,8>&q,double h[8]){
    const Point src[4]={{0,0},{1,0},{1,1},{0,1}};
    double a[8][9]{};
    for(int i=0;i<4;i++){
        const double u=src[i].x,v=src[i].y,x=q[i*2],y=q[i*2+1];
        const int r=i*2;
        a[r][0]=u;a[r][1]=v;a[r][2]=1;a[r][6]=-u*x;a[r][7]=-v*x;a[r][8]=x;
        a[r+1][3]=u;a[r+1][4]=v;a[r+1][5]=1;a[r+1][6]=-u*y;a[r+1][7]=-v*y;a[r+1][8]=y;
    }
    for(int col=0;col<8;col++){
        int pivot=col;
        for(int row=col+1;row<8;row++)if(std::abs(a[row][col])>std::abs(a[pivot][col]))pivot=row;
        if(std::abs(a[pivot][col])<1e-10)return false;
        if(pivot!=col)for(int j=col;j<9;j++)std::swap(a[pivot][j],a[col][j]);
        const double div=a[col][col];for(int j=col;j<9;j++)a[col][j]/=div;
        for(int row=0;row<8;row++)if(row!=col){const double f=a[row][col];for(int j=col;j<9;j++)a[row][j]-=f*a[col][j];}
    }
    for(int i=0;i<8;i++)h[i]=a[i][8];
    return true;
}
Point mapPoint(const double h[8],double u,double v){
    const double d=h[6]*u+h[7]*v+1.0;
    return {(h[0]*u+h[1]*v+h[2])/d,(h[3]*u+h[4]*v+h[5])/d};
}
void addVertex(double x,double y,double u,double v){
    gs_color(0xFFFFFFFF);
    gs_texcoord((float)u,(float)v,0);
    gs_vertex2f((float)x,(float)y);
}

void pinfx_filter_video_render(void*data,gs_effect_t*){
    auto*c=static_cast<PinFXFilter*>(data);
    const uint64_t frame=c->renderFrames.fetch_add(1)+1;
    const bool trace=(frame<=5 || frame%120==0);
    const char *filterName=obs_source_get_name(c->filterSource);
    obs_source_t*parent=obs_filter_get_parent(c->filterSource);
    const bool edit=c->editMode.load();
    if(parent){
        obs_source_t*old=c->lastParent.exchange(parent);
        bool oldEdit=c->lastEditMode.exchange(edit);
        bool sent=c->stateSent.exchange(true);
        if(!sent||old!=parent||oldEdit!=edit){
            blog(LOG_INFO,"[3D PinFX][TARGET] filter='%s' parent='%s' edit=%d",
                 filterName,obs_source_get_name(parent),(int)edit);
            queue_overlay_target(parent,edit,false);
        }
    }
    obs_source_t*target=obs_filter_get_target(c->filterSource);
    const uint32_t w=target?obs_source_get_base_width(target):0;
    const uint32_t h=target?obs_source_get_base_height(target):0;
    if(trace) blog(LOG_INFO,"[3D PinFX][RENDER %llu] filter='%s' parent='%s' target='%s' targetSize=%ux%u edit=%d zoom=%.3f",
        (unsigned long long)frame,filterName,parent?obs_source_get_name(parent):"(null)",
        target?obs_source_get_name(target):"(null)",w,h,(int)edit,c->zoom);
    auto fail=[&](const char *stage,const char *detail){
        const uint64_t n=c->renderFailures.fetch_add(1)+1;
        if(n<=20 || n%120==0)
            blog(LOG_ERROR,"[3D PinFX][RENDER-FAIL] frame=%llu failure=%llu stage=%s detail=%s",
                 (unsigned long long)frame,(unsigned long long)n,stage,detail);
        obs_source_skip_video_filter(c->filterSource);
    };
    if(!target||!w||!h){fail("input","filter target is null or has zero dimensions");return;}
    if(!c->render){
        c->render=gs_texrender_create(GS_RGBA,GS_ZS_NONE);
        if(!c->render){fail("texrender-create","gs_texrender_create returned null");return;}
        blog(LOG_INFO,"[3D PinFX][GPU] created texrender=%p format=GS_RGBA",c->render);
    }
    gs_texrender_reset(c->render);
    if(!gs_texrender_begin(c->render,w,h)){fail("texrender-begin","gs_texrender_begin returned false");return;}
    gs_viewport_push();gs_matrix_push();
    gs_ortho(0.0f,(float)w,0.0f,(float)h,-100.0f,100.0f);
    gs_set_viewport(0,0,(int)w,(int)h);
    gs_blend_state_push();gs_reset_blend_state();
    struct vec4 clearColor;vec4_zero(&clearColor);
    gs_clear(GS_CLEAR_COLOR,&clearColor,0.0f,0);
    obs_source_video_render(target);
    gs_blend_state_pop();gs_matrix_pop();gs_viewport_pop();
    gs_texrender_end(c->render);
    gs_texture_t*tex=gs_texrender_get_texture(c->render);
    if(!tex){fail("texrender-texture","gs_texrender_get_texture returned null");return;}
    if(trace)blog(LOG_INFO,"[3D PinFX][GPU] source texture=%p size=%ux%u",tex,w,h);
    double homography[8];
    if(!solveHomography(c->corners,homography)){fail("homography","corner coordinates produce a singular matrix");return;}
    gs_effect_t*effect=obs_get_base_effect(OBS_EFFECT_DEFAULT);
    if(!effect){fail("effect","obs_get_base_effect returned null");return;}
    gs_eparam_t*image=gs_effect_get_param_by_name(effect,"image");
    if(!image){fail("effect-param","base effect has no parameter named image");return;}
    if(trace)blog(LOG_INFO,"[3D PinFX][EFFECT] effect=%p imageParam=%p technique=Draw",effect,image);
    gs_viewport_push();gs_projection_push();gs_matrix_push();
    gs_ortho(0.0f,(float)w,0.0f,(float)h,-100.0f,100.0f);
    gs_set_viewport(0,0,(int)w,(int)h);
    gs_effect_set_texture(image,tex);
    const double zoom=std::clamp((double)c->zoom,0.1,4.0);
    constexpr int divisions=32;
    uint64_t passes=0;
    while(gs_effect_loop(effect,"Draw")){
        passes++;gs_render_start(true);
        for(int y=0;y<divisions;y++)for(int x=0;x<divisions;x++){
            const double u0=(double)x/divisions,u1=(double)(x+1)/divisions;
            const double v0=(double)y/divisions,v1=(double)(y+1)/divisions;
            const Point p00=mapPoint(homography,u0,v0),p10=mapPoint(homography,u1,v0);
            const Point p11=mapPoint(homography,u1,v1),p01=mapPoint(homography,u0,v1);
            const auto tu=[zoom](double u){return 0.5+(u-0.5)/zoom;};
            const auto tv=[zoom](double v){return 0.5+(v-0.5)/zoom;};
            addVertex(p00.x*w,p00.y*h,tu(u0),1.0-tv(v0));
            addVertex(p10.x*w,p10.y*h,tu(u1),1.0-tv(v0));
            addVertex(p11.x*w,p11.y*h,tu(u1),1.0-tv(v1));
            addVertex(p00.x*w,p00.y*h,tu(u0),1.0-tv(v0));
            addVertex(p11.x*w,p11.y*h,tu(u1),1.0-tv(v1));
            addVertex(p01.x*w,p01.y*h,tu(u0),1.0-tv(v1));
        }
        gs_render_stop(GS_TRIS);
    }
    gs_matrix_pop();gs_projection_pop();gs_viewport_pop();
    if(trace||passes!=1)blog(passes==1?LOG_INFO:LOG_WARNING,
        "[3D PinFX][DRAW] frame=%llu effectPasses=%llu triangles=%d vertices=%d zoom=%.3f",
        (unsigned long long)frame,(unsigned long long)passes,divisions*divisions*2,divisions*divisions*6,c->zoom);
    if(passes==0)fail("effect-loop","gs_effect_loop(Draw) produced zero passes");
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
