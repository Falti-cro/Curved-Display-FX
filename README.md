# Curved FX

An OBS Studio filter for mapping a source onto a user-defined contour.

## Workflow

1. Add the filter to a source.
2. Start **Capture Target Contour**.
3. In the OBS filter preview, left-click points along the target outline.
4. Right-click to finish capturing the contour.

The captured polygon is triangulated and the source texture is mapped to it. The filter also provides a **Horizontal Scale** control.

The current implementation uses a captured contour. It is not a fixed cylindrical-screen preset, and it does not provide a drag-handle editor for the contour.

## Requirements

- OBS Studio 28.1.2
- Windows x64
- Visual Studio 2022 / MSVC
- CMake 3.20 or newer

## Installation

Download the latest installer from [GitHub Releases](https://github.com/Falti-cro/obs-curved-fx/releases):

**Curved-FX-Setup-vX.Y.Z.exe**

Close OBS Studio before installing, then restart OBS.

## Build

GitHub Actions builds the Windows x64 installer and runs the curved-surface geometry tests. Tagged versions (vX.Y.Z) are published as GitHub Releases.
