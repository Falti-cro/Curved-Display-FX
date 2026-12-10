#include <obs-module.h>
#include <obs.h>
#include <obs-source.h>
#include <obs-properties.h>
#include "curved-surface-geometry.hpp"
#include <algorithm>
#include <cmath>

OBS_DECLARE_MODULE()
#ifndef PLUGIN_BUILD_VERSION
#define PLUGIN_BUILD_VERSION "development"
#endif

namespace {
struct CurvedDisplayFilter {
    obs_source_t *source=nullptr;
    gs_texrender_t *capture=nullptr, *aa=nullptr;
    enum gs_color_space space=GS_CS_SRGB;
    bool processed=false;
    float curvature=55.0f, arcAngle=120.0f, horizontalScale=100.0f;
};
const char *filter_name(void*) { return "Curved Display FX"; }
void load(CurvedDisplayFilter *c, obs_data_t *s) {
    c->curvature=(float)obs_data_get_double(s,"curvature");
    c->arcAngle=(float)obs_data_get_double(s,"arc_angle");
    c->horizontalScale=(float)obs_data_get_double(s,"horizontal_scale");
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
obs_properties_t *properties(void*) {
    auto *p=obs_properties_create();
    obs_properties_add_float_slider(p,"curvature","Curvature",0,100,1);
    obs_properties_add_float_slider(p,"arc_angle","Arc Angle (°)",20,170,1);
    obs_properties_add_float_slider(p,"horizontal_scale","Horizontal Scale (%)",50,150,1);
    return p;
}
void defaults(obs_data_t *s) {
    obs_data_set_default_double(s,"curvature",55);
    obs_data_set_default_double(s,"arc_angle",120);
    obs_data_set_default_double(s,"horizontal_scale",100);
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
    using namespace curved_display::geometry;
    Surface surface=flat_rectangle();
    const double strength=std::clamp((double)c->curvature/100.0,0.0,1.0);
    const double halfAngle=std::clamp((double)c->arcAngle,1.0,170.0)*0.008726646259971648;
    // Circular-arc sagitta, expressed in source-height units. Curvature
    // controls how much of that geometric bend is applied.
    const double sagittaX=0.5*std::tan(halfAngle*0.5)*strength;
    const double aspect=(h>0)?(double)w/(double)h:1.0;
    const double sagittaY=std::clamp(sagittaX*aspect,0.0,0.28);
    const double handle=4.0*sagittaY/3.0;

    // The top edge bows down and the bottom edge bows up, matching the
    // concave display profile. Side boundaries remain independently defined
    // and can be extended to user-controlled curves later.
    surface.top.p1.y=handle;
    surface.top.p2.y=handle;
    surface.bottom.p1.y=1.0-handle;
    surface.bottom.p2.y=1.0-handle;
    return surface;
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
    gs_texture_t *src=gs_texrender_get_texture(c->capture); if(!src)return;
    auto *e=obs_get_base_effect(OBS_EFFECT_DEFAULT);
    auto *image=gs_effect_get_param_by_name(e,"image");
    float mult=1; const char *tech=technique(gs_get_color_space(),c->space,&mult);
    gs_effect_set_texture_srgb(image,src);gs_effect_set_float(gs_effect_get_param_by_name(e,"multiplier"),mult);
    const auto current=gs_get_color_space();const auto fmt=gs_get_format_from_space(current);
    constexpr uint32_t aaScale=4;uint32_t aw=w*aaScale,ah=h*aaScale;
    if(!c->aa||gs_texrender_get_format(c->aa)!=fmt){if(c->aa)gs_texrender_destroy(c->aa);c->aa=gs_texrender_create(fmt,GS_ZS_NONE);}else gs_texrender_reset(c->aa);
    if(c->aa&&gs_texrender_begin_with_color_space(c->aa,aw,ah,current)){
        gs_viewport_push();gs_projection_push();gs_matrix_push();gs_set_viewport(0,0,(int)aw,(int)ah);gs_ortho(0,(float)aw,0,(float)ah,-100,100);
        struct vec4 clear;vec4_zero(&clear);gs_clear(GS_CLEAR_COLOR,&clear,0,0);
        bool prev=gs_framebuffer_srgb_enabled();gs_enable_framebuffer_srgb(true);
        gs_blend_state_push();gs_blend_function_separate(GS_BLEND_ONE,GS_BLEND_INVSRCALPHA,GS_BLEND_ONE,GS_BLEND_INVSRCALPHA);
        const auto surface=make_surface(c,w,h);
        while(gs_effect_loop(e,tech)){gs_render_start(true);constexpr int nx=96,ny=32;for(int y=0;y<ny;y++)for(int x=0;x<nx;x++){double u0=(double)x/nx,u1=(double)(x+1)/nx,v0=(double)y/ny,v1=(double)(y+1)/ny;vertex(c,surface,u0,v0,aw,ah);vertex(c,surface,u1,v0,aw,ah);vertex(c,surface,u1,v1,aw,ah);vertex(c,surface,u0,v0,aw,ah);vertex(c,surface,u1,v1,aw,ah);vertex(c,surface,u0,v1,aw,ah);}gs_render_stop(GS_TRIS);}
        gs_blend_state_pop();gs_matrix_pop();gs_projection_pop();gs_viewport_pop();gs_texrender_end(c->aa);gs_enable_framebuffer_srgb(prev);
        auto *tex=gs_texrender_get_texture(c->aa);if(tex){gs_effect_set_texture_srgb(image,tex);gs_effect_set_float(gs_effect_get_param_by_name(e,"multiplier"),1.0f);gs_sampler_info si{};si.filter=GS_FILTER_LINEAR;si.address_u=GS_ADDRESS_CLAMP;si.address_v=GS_ADDRESS_CLAMP;auto *sampler=gs_samplerstate_create(&si);if(sampler)gs_effect_set_next_sampler(image,sampler);bool old=gs_framebuffer_srgb_enabled();gs_enable_framebuffer_srgb(true);while(gs_effect_loop(e,"Draw"))gs_draw_sprite(tex,0,w,h);if(sampler)gs_samplerstate_destroy(sampler);gs_enable_framebuffer_srgb(old);return;}
    }
    gs_effect_set_texture_srgb(image,src);gs_effect_set_float(gs_effect_get_param_by_name(e,"multiplier"),mult);
    const auto surface=make_surface(c,w,h);
    while(gs_effect_loop(e,tech)){gs_render_start(true);constexpr int nx=96,ny=32;for(int y=0;y<ny;y++)for(int x=0;x<nx;x++){double u0=(double)x/nx,u1=(double)(x+1)/nx,v0=(double)y/ny,v1=(double)(y+1)/ny;vertex(c,surface,u0,v0,w,h);vertex(c,surface,u1,v0,w,h);vertex(c,surface,u1,v1,w,h);vertex(c,surface,u0,v0,w,h);vertex(c,surface,u1,v1,w,h);vertex(c,surface,u0,v1,w,h);}gs_render_stop(GS_TRIS);}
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
        c->space=space;
        c->processed=true;
    }
    draw(c,w,h);
}
void video_tick(void *data,float seconds){UNUSED_PARAMETER(seconds);((CurvedDisplayFilter*)data)->processed=false;}
obs_source_info info={};
}
MODULE_EXPORT const char *obs_module_description(void){return "Curved Display FX - cylindrical display curvature filter for OBS Studio";}
bool obs_module_load(void){
    info.id="curved_display_fx_filter";info.type=OBS_SOURCE_TYPE_FILTER;info.output_flags=OBS_SOURCE_VIDEO|OBS_SOURCE_SRGB;
    info.get_name=filter_name;info.create=create;info.destroy=destroy;info.get_properties=properties;info.get_defaults=defaults;info.update=update;info.video_render=video_render;info.video_tick=video_tick;
    obs_register_source(&info);blog(LOG_INFO,"[curved-display-fx] Filter registered (build %s)",PLUGIN_BUILD_VERSION);return true;
}
