#include <obs-module.h>
#include <obs.h>
#include <obs-source.h>
#include <obs-properties.h>
#include <obs-frontend-api.h>
#include <QApplication>
#include <QCoreApplication>
#include <QMetaObject>
#include <atomic>
#include "pinfx-preview-overlay.hpp"

OBS_DECLARE_MODULE()

#ifndef PLUGIN_BUILD_VERSION
#define PLUGIN_BUILD_VERSION "development"
#endif

namespace {

struct PinFXFilter {
    obs_source_t *filterSource = nullptr;
    std::atomic_bool editMode{false};
    std::atomic<obs_source_t *> lastParent{nullptr};
    std::atomic_bool lastEditMode{false};
    std::atomic_bool stateSent{false};
};

PinFXPreviewOverlay *previewOverlay = nullptr;

const char *pinfx_filter_name(void *)
{
    return "3D PinFX";
}

void queue_overlay_target(obs_source_t *parent, bool enabled, bool clear)
{
    obs_source_t *parentRef = parent ? obs_source_get_ref(parent) : nullptr;
    QCoreApplication *app = QCoreApplication::instance();
    if (!app) {
        if (parentRef)
            obs_source_release(parentRef);
        return;
    }

    const bool queued = QMetaObject::invokeMethod(
        app, [parentRef, enabled, clear]() {
            if (previewOverlay && parentRef) {
                if (clear)
                    previewOverlay->clearEditTarget(parentRef);
                else
                    previewOverlay->setEditTarget(parentRef, enabled);
            }
            if (parentRef)
                obs_source_release(parentRef);
        }, Qt::QueuedConnection);

    if (!queued && parentRef)
        obs_source_release(parentRef);
}

void *pinfx_filter_create(obs_data_t *settings, obs_source_t *source)
{
    auto *filter = new PinFXFilter;
    filter->filterSource = obs_source_get_ref(source);
    filter->editMode.store(obs_data_get_bool(settings, "edit_mode"));
    return filter;
}

void pinfx_filter_destroy(void *data)
{
    auto *filter = static_cast<PinFXFilter *>(data);
    if (filter->filterSource)
        obs_source_release(filter->filterSource);
    delete filter;
}

void pinfx_filter_remove(void *, obs_source_t *parent)
{
    if (parent)
        queue_overlay_target(parent, false, true);
}

obs_properties_t *pinfx_filter_properties(void *)
{
    obs_properties_t *properties = obs_properties_create();
    obs_properties_add_bool(properties, "edit_mode", "Edit Corner Pin");
    obs_properties_add_float_slider(properties, "zoom", "Zoom", 0.1, 4.0, 0.01);
    return properties;
}

void pinfx_filter_defaults(obs_data_t *settings)
{
    obs_data_set_default_bool(settings, "edit_mode", false);
    obs_data_set_default_double(settings, "zoom", 1.0);
    obs_data_set_default_double(settings, "corner_tl_x", 0.0);
    obs_data_set_default_double(settings, "corner_tl_y", 0.0);
    obs_data_set_default_double(settings, "corner_tr_x", 1.0);
    obs_data_set_default_double(settings, "corner_tr_y", 0.0);
    obs_data_set_default_double(settings, "corner_br_x", 1.0);
    obs_data_set_default_double(settings, "corner_br_y", 1.0);
    obs_data_set_default_double(settings, "corner_bl_x", 0.0);
    obs_data_set_default_double(settings, "corner_bl_y", 1.0);
}

void pinfx_filter_update(void *data, obs_data_t *settings)
{
    auto *filter = static_cast<PinFXFilter *>(data);
    const bool edit = obs_data_get_bool(settings, "edit_mode");
    filter->editMode.store(edit);
}

void pinfx_filter_video_render(void *data, gs_effect_t *effect)
{
    auto *filter = static_cast<PinFXFilter *>(data);
    (void)effect;
    obs_source_t *parent = obs_filter_get_parent(filter->filterSource);
    const bool edit = filter->editMode.load();

    if (parent) {
        const obs_source_t *previousParent = filter->lastParent.exchange(parent);
        const bool previousEdit = filter->lastEditMode.exchange(edit);
        const bool hadState = filter->stateSent.exchange(true);
        if (!hadState || previousParent != parent || previousEdit != edit)
            queue_overlay_target(parent, edit, false);
    }

    if (!obs_source_process_filter_begin(
            filter->filterSource, GS_RGBA, OBS_ALLOW_DIRECT_RENDERING))
        return;

    obs_source_process_filter_end(
        filter->filterSource, obs_get_base_effect(OBS_EFFECT_DEFAULT), 0, 0);
}

obs_source_info pinfx_filter_info = {};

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
    pinfx_filter_info.get_properties = pinfx_filter_properties;
    pinfx_filter_info.get_defaults = pinfx_filter_defaults;
    pinfx_filter_info.update = pinfx_filter_update;
    pinfx_filter_info.video_render = pinfx_filter_video_render;
    pinfx_filter_info.filter_remove = pinfx_filter_remove;

    obs_register_source(&pinfx_filter_info);
    blog(LOG_INFO, "[3d-pinfx] Filter registered (build %s)", PLUGIN_BUILD_VERSION);

    previewOverlay = new PinFXPreviewOverlay(QApplication::instance());
    previewOverlay->start();
    return true;
}

void obs_module_unload(void)
{
    delete previewOverlay;
    previewOverlay = nullptr;
}
