#include <obs-module.h>
#include <obs.h>
#include <obs-source.h>

#include <QApplication>

#include "pinfx-preview-overlay.hpp"

OBS_DECLARE_MODULE()

#ifndef PLUGIN_BUILD_VERSION
#define PLUGIN_BUILD_VERSION "development"
#endif

namespace {
struct PinFXFilter {
    obs_source_t *source;
};

const char *pinfx_filter_name(void *)
{
    return "3D PinFX";
}

void *pinfx_filter_create(obs_data_t *, obs_source_t *source)
{
    return new PinFXFilter{source};
}

void pinfx_filter_destroy(void *data)
{
    delete static_cast<PinFXFilter *>(data);
}

void pinfx_filter_video_render(void *data, gs_effect_t *effect)
{
    auto *filter = static_cast<PinFXFilter *>(data);
    obs_source_t *target = obs_filter_get_target(filter->source);
    if (!target)
        return;

    if (!obs_source_process_filter_begin(filter->source, GS_RGBA,
                                         OBS_ALLOW_DIRECT_RENDERING))
        return;

    obs_source_process_filter_end(filter->source, effect,
                                  obs_source_get_base_width(target),
                                  obs_source_get_base_height(target));
}

obs_source_info pinfx_filter_info = {};
PinFXPreviewOverlay *previewOverlay = nullptr;
} // namespace

MODULE_EXPORT const char *obs_module_description(void)
{
    return "3D PinFX - interactive perspective corner pin for OBS Studio";
}

bool obs_module_load(void)
{
    pinfx_filter_info.id = "3d_pinfx_filter";
    pinfx_filter_info.type = OBS_SOURCE_TYPE_FILTER;
    pinfx_filter_info.output_flags = OBS_SOURCE_VIDEO;
    pinfx_filter_info.get_name = pinfx_filter_name;
    pinfx_filter_info.create = pinfx_filter_create;
    pinfx_filter_info.destroy = pinfx_filter_destroy;
    pinfx_filter_info.video_render = pinfx_filter_video_render;
    obs_register_source(&pinfx_filter_info);

    blog(LOG_INFO, "[3d-pinfx] Filter registered (build %s)",
         PLUGIN_BUILD_VERSION);

    previewOverlay = new PinFXPreviewOverlay(QApplication::instance());
    previewOverlay->start();

    return true;
}

void obs_module_unload(void)
{
    delete previewOverlay;
    previewOverlay = nullptr;
}
