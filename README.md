# 3D Perspective FX

OBS Studio video filter that applies a projective transform (four-point corner pin) to an input source. The transformed image is rendered as a subdivided mesh, allowing the perspective transform to be combined with Bezier deformation of the top and bottom edges.

## Geometry

- Four independently positioned destination corners: top-left, top-right, bottom-right and bottom-left.
- A projective homography maps the rectangular source image to the edited quadrilateral.
- The quadrilateral is kept valid during editing; corners cannot cross and invert the shape.
- The mesh is subdivided into a 32 × 32 grid.
- Two cubic Bezier control points per horizontal edge deform the top and bottom boundaries. Their vertical offset and horizontal position are editable.
- Horizontal distortion remaps texture coordinates without changing the destination geometry or crop bounds.

## Editing in the OBS filter preview

The transform is edited directly over the source in the OBS filter-properties preview:

- Drag a corner to move it.
- Drag an edge to move that side.
- Hold **Shift** while dragging an edge to move the side in parallel.
- Hold **Shift** or **Alt** while dragging a corner to constrain movement to one dimension.
- Drag a Bezier handle to change the corresponding top or bottom edge curve. Move it horizontally to reposition the control point.
- Hold a corner and use the arrow keys for one-pixel adjustments.

The preview overlay is attached to the selected filter target. Drag operations are recorded in the preview-control undo history.

## Filter controls

- **Zoom** — scales the input around its center before the perspective transform.
- **Rotation** — rotates the input; includes 90-degree rotation buttons.
- **Horizontal Distortion** — redistributes horizontal texture sampling while preserving the output quad.
- **Flip H / Flip V** — mirrors the input texture.
- **Perspective Guides** — optionally draws the transformed perspective boundary lines over the image; guide color is configurable.

## Rendering

- OBS graphics pipeline; no external rendering runtime.
- 32 × 32 tessellated triangle mesh for the projective/curved surface.
- 4× supersampling in each dimension, followed by linear downsampling for antialiasing.
- OBS color-space-aware rendering paths, including SDR/HDR conversion handling.
- Source dimensions and color space are obtained from the OBS filter target.

## Requirements

- OBS Studio 28.1.2
- Windows x64

## Installation

Download either package from [GitHub Releases](https://github.com/Falti-cro/3D-Perspective-FX/releases):

- **OBS-3D-Perspective-FX-vX.Y.Z.zip** — manual installation.
- **3D-Perspective-FX-vX.Y.Z.exe** — Windows installer.

Close OBS Studio before installing, then restart OBS.

## Build

The project uses CMake, Visual Studio 2022 / MSVC, Qt 6.3.1 and the OBS Studio 28 plugin API.

GitHub Actions builds the Windows x64 plugin and installer. A tag named `vX.Y.Z` triggers a release build and publishes both packages as GitHub Release assets.
