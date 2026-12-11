# Curved FX

A real-time curved-display effect for OBS Studio. Map an ordinary video source onto a horizontally curved virtual display using a GPU-rendered cylindrical projection mesh.

## Controls

- **Curvature** blends between a flat image and the cylindrical screen projection.
- **Arc Angle** controls how far the virtual display wraps around the viewer.
- **Horizontal Scale** adjusts the displayed width.

The first implementation focuses on horizontal curvature. It is an OBS video filter and does not require a separate editor window or preview overlay.

## Requirements

- OBS Studio 28.1.2
- Windows x64
- Visual Studio 2022 / MSVC
- CMake 3.20 or newer

## Installation

Open the [GitHub Releases](https://github.com/Falti-cro/Curved-Display-FX/releases) page and download the latest **Curved-FX-Setup-vX.Y.Z.exe** installer. Close OBS Studio, run the installer, and restart OBS Studio.

## Build and versioning

GitHub Actions builds against OBS Studio 28.1.2, runs the curved-surface geometry tests, and uploads a versioned installer artifact. Tagged versions (vX.Y.Z) are published as GitHub Releases with the installer attached. Development builds use 0.2.0-dev; official releases use an explicit semantic version independent of the Actions run number.

## Rendering

The filter captures its input into an OBS texture, maps it onto a subdivided cylindrical projection mesh, and uses a 4× supersampled intermediate target with linear downsampling for antialiasing. OBS color-space handling is retained, including the supported SDR and HDR conversion techniques.
