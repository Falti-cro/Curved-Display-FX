#include <obs-module.h>

#include <QApplication>
#include <QMainWindow>
#include <QWidget>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("obs-3d-pinfx", "en-US")

#ifndef PLUGIN_BUILD_VERSION
#define PLUGIN_BUILD_VERSION "development"
#endif

MODULE_EXPORT const char *obs_module_description(void)
{
    return "3D PinFX - interactive perspective corner pin for OBS Studio";
}

bool obs_module_load(void)
{
    blog(LOG_INFO, "[3d-pinfx] Module loaded (build %s)", PLUGIN_BUILD_VERSION);
    return true;
}

void obs_module_unload(void)
{
}
