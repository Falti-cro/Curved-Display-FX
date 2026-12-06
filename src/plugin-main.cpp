#include <obs-module.h>
#include <obs.h>
#include <obs-source.h>
#include <obs-properties.h>
#include <obs-frontend-api.h>
#include <QApplication>
#include "pinfx-preview-overlay.hpp"
OBS_DECLARE_MODULE()
#ifndef PLUGIN_BUILD_VERSION
#define PLUGIN_BUILD_VERSION "development"
#endif
namespace {
struct PinFXFilter { obs_source_t *parentSource; };
PinFXPreviewOverlay *previewOverlay=nullptr;
const char *pinfx_filter_name(void *) { return "3D PinFX"; }
void *pinfx_filter_create(obs_data_t *settings,obs_source_t *source)
{
 auto *f=new PinFXFilter{obs_source_get_ref(source)};
 const bool edit=obs_data_get_bool(settings,"edit_mode");
 blog(LOG_INFO,"[3d-pinfx] FILTER CREATE source='%s' ptr=%p edit_mode=%s",
      obs_source_get_name(source),source,edit?"true":"false");
 if(previewOverlay)previewOverlay->setEditTarget(source,edit);
 else blog(LOG_WARNING,"[3d-pinfx] FILTER CREATE: preview overlay controller is null");
 return f;
}
void pinfx_filter_destroy(void *data)
{
 auto *f=static_cast<PinFXFilter*>(data);
 blog(LOG_INFO,"[3d-pinfx] FILTER DESTROY source='%s' ptr=%p",
      f->parentSource?obs_source_get_name(f->parentSource):"(null)",f->parentSource);
 if(previewOverlay)previewOverlay->clearEditTarget(f->parentSource);
 obs_source_release(f->parentSource);delete f;
}
obs_properties_t *pinfx_filter_properties(void *)
{
 obs_properties_t *p=obs_properties_create();
 obs_properties_add_bool(p,"edit_mode","Edit Mode");
 return p;
}
void pinfx_filter_defaults(obs_data_t *settings)
{
 obs_data_set_default_bool(settings,"edit_mode",false);
}
void pinfx_filter_update(void *data,obs_data_t *settings)
{
 auto *f=static_cast<PinFXFilter*>(data);
 const bool edit=obs_data_get_bool(settings,"edit_mode");
 blog(LOG_INFO,"[3d-pinfx] FILTER UPDATE source='%s' ptr=%p edit_mode=%s",
      obs_source_get_name(f->parentSource),f->parentSource,edit?"true":"false");
 if(previewOverlay)previewOverlay->setEditTarget(f->parentSource,edit);
 else blog(LOG_WARNING,"[3d-pinfx] FILTER UPDATE: preview overlay controller is null");
}
void pinfx_filter_video_render(void *data,gs_effect_t *effect)
{
 auto *f=static_cast<PinFXFilter*>(data);(void)effect;
 if(!obs_source_process_filter_begin(f->parentSource,GS_RGBA,OBS_ALLOW_DIRECT_RENDERING))return;
 obs_source_process_filter_end(f->parentSource,obs_get_base_effect(OBS_EFFECT_DEFAULT),0,0);
}
obs_source_info pinfx_filter_info={};
}
MODULE_EXPORT const char *obs_module_description(void)
{
 return "3D PinFX - interactive perspective corner pin for OBS Studio";
}
bool obs_module_load(void)
{
 pinfx_filter_info.id="3d_pinfx_filter";
 pinfx_filter_info.type=OBS_SOURCE_TYPE_FILTER;
 pinfx_filter_info.output_flags=OBS_SOURCE_VIDEO;
 pinfx_filter_info.get_name=pinfx_filter_name;
 pinfx_filter_info.create=pinfx_filter_create;
 pinfx_filter_info.destroy=pinfx_filter_destroy;
 pinfx_filter_info.get_properties=pinfx_filter_properties;
 pinfx_filter_info.get_defaults=pinfx_filter_defaults;
 pinfx_filter_info.update=pinfx_filter_update;
 pinfx_filter_info.video_render=pinfx_filter_video_render;
 obs_register_source(&pinfx_filter_info);
 blog(LOG_INFO,"[3d-pinfx] Filter registered (build %s)",PLUGIN_BUILD_VERSION);
 previewOverlay=new PinFXPreviewOverlay(QApplication::instance());
 previewOverlay->start();
 return true;
}
void obs_module_unload(void)
{
 delete previewOverlay;previewOverlay=nullptr;
}
