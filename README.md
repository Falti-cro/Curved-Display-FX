# 3D PinFX

A real-time 3D perspective and corner pin effect for OBS Studio.

**Adjust all four corners directly in the main OBS preview — no sliders, no separate editor window.**

## Build baseline

- OBS Studio 28.1.2
- Windows x64
- Visual Studio 2022 / MSVC
- Qt 6.3.1 from the OBS 28 build dependencies
- CMake

The GitHub Actions workflow caches the OBS 28.1.2 source checkout, its built SDK and downloaded Windows dependencies separately. Plugin changes therefore do not require rebuilding OBS.

## Current status

Initial plugin skeleton and reproducible OBS 28 build infrastructure. The preview overlay and perspective transformation will be implemented in subsequent steps.

## CI cache strategy

GitHub Actions maintains two independent caches:

1. The OBS Studio 28.1.2 source checkout, including recursive submodules.
2. The built OBS 28 SDK and its Windows build dependencies.

These caches are separate from the plugin build directory. Once the initial OBS SDK cache has been populated, later plugin builds can reuse the OBS libraries and dependencies without rebuilding OBS.
