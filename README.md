# Curved Display FX

A real-time curved-display effect for OBS Studio. Map an ordinary video source onto a horizontally curved virtual display using a GPU-rendered cylindrical projection mesh.

## Initial controls

- **Curvature** blends between a flat image and the cylindrical screen projection.
- **Arc Angle** controls how far the virtual display wraps around the viewer.
- **Horizontal Scale** adjusts the displayed width.

The first implementation focuses on horizontal curvature. It is an OBS video filter and does not require a separate editor window or preview overlay.

## Build baseline

- OBS Studio 28.1.2
- Windows x64
- Visual Studio 2022 / MSVC
- CMake 3.20 or newer

GitHub Actions builds against the OBS 28.1.2 SDK and packages the plugin DLL and a Windows setup executable.

## Local build

```powershell
cmake -S . -B build-plugin -A x64 -DOBS_SDK_ROOT="C:\path\to\obs-studio"
cmake --build build-plugin --config Release
```

The resulting module is `curved-display-fx.dll`. Install it to OBS' `obs-plugins/64bit` directory.

## Rendering

The filter captures its input into an OBS texture, maps it onto a subdivided cylindrical projection mesh, and uses a 4× supersampled intermediate target with linear downsampling for antialiasing. OBS color-space handling is retained, including the supported SDR and HDR conversion techniques.

## Project status

Initial implementation. The first CI build verifies compilation and packaging on the OBS 28.1.2 / Windows x64 baseline. Visual tuning and additional display-shaping controls can follow after runtime testing.
