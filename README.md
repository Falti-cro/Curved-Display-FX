# Curved FX

An OBS Studio filter for mapping an OBS source onto a user-defined display surface.

## Workflows

### Manual contour capture
1. Add the filter to a source.
2. Start **Capture Target Contour**.
3. Trace the target outline in the capture canvas.
4. Finish and apply the contour.

### Studio template import (planned)
Import a PNG studio image whose LED/display opening is transparent. Curved FX will analyse the alpha channel, extract and clean the display boundary, build a mesh, and map the OBS source into that shape. The workflow is designed for different studio layouts and irregular display silhouettes, not a fixed screen preset.

The alpha mask describes the 2D target silhouette. It does not by itself describe depth or the full 3D projection; those require additional calibration or user adjustment.

## Geometry
The general representation is a 2D boundary polygon plus a triangulated mesh with explicit source UV coordinates. A four-sided surface may additionally use four cubic Bezier boundaries and a Coons patch as a compact editable representation. The general mesh path must not depend on that special case.

Initial template-import scope: one connected transparent region without holes. Multiple disconnected regions and holes are future extensions.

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