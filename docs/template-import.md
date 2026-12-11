# Template Import — technical design

## Purpose
Add a reusable **Template Import** workflow to Curved FX. The user supplies a studio/background PNG with the intended LED/display opening represented by transparency. The plugin derives a target silhouette from the alpha channel and maps the OBS source into it.

This is not a studio-specific preset and must not assume a rectangular, cylindrical, symmetric, or fixed-aspect-ratio display.

## Core data model
The general model is a 2D mesh:
- boundary: ordered, normalized target-contour points in output/template coordinates.
- vertices: destination positions in normalized output coordinates.
- uv: source texture coordinates for each mesh vertex.
- indices: triangle indices referencing the mesh vertices.
- template: source image dimensions and alpha-threshold/import metadata.

The mesh owns the mapping. Do not infer source UVs from the contour bounding box at render time; store UVs explicitly so calibration and future projection models can alter the mapping without changing the boundary.

The existing Surface / four-cubic-Bezier Coons patch remains a specialised editable representation for suitable four-sided surfaces. It is not the universal storage format and must not constrain arbitrary silhouettes.

## Import pipeline
1. **Load** — user selects a PNG through a native file dialog. Decode with Qt image facilities; preserve alpha.
2. **Mask** — classify transparent pixels using a configurable alpha threshold. Initial default should be conservative and exposed for adjustment.
3. **Connected components** — identify transparent regions; initial version selects the largest valid component and reports if other significant components exist.
4. **Boundary extraction** — trace the selected component as an ordered closed contour. Preserve concavities; reject degenerate/self-intersecting results.
5. **Cleanup** — remove duplicate/collinear points, simplify with a bounded geometric error, and retain enough points to preserve corners and curvature.
6. **Mesh generation** — triangulate the cleaned polygon. Generate explicit UVs from a documented initial mapping (normalized template/image coordinates); do not silently assume that the bounding-box mapping is a perspective calibration.
7. **Preview/calibration** — show the template and extracted contour, allow threshold and simplification adjustment, and provide interactive control points / calibration handles.
8. **Persist** — store a versioned geometry payload in OBS filter settings. Do not store an absolute image path as the only source of truth; persist extracted geometry and UVs so the filter remains usable if the original PNG moves.

## Projection and calibration
An alpha silhouette defines only a 2D boundary. It does not contain enough information to uniquely recover physical depth, surface normals, or the mapping from a rectangular source onto a genuinely 3D surface.

Therefore separate:
- **Silhouette fitting:** where the target is.
- **Texture/projection calibration:** which source coordinate maps to each target point.
- **Optional 3D model:** future extension for depth-aware or physically correct projection.

The first useful implementation should provide a robust 2D mesh mapping and interactive UV/calibration controls. A four-sided template can optionally be fitted to four cubic Bezier boundaries and evaluated as a Coons patch, but only when the shape is topologically suitable and the fit error is acceptable.

## Initial supported scope
- PNG with a meaningful alpha channel.
- One connected transparent target region.
- Concave and asymmetric silhouettes.
- Polygon triangulation with explicit UVs.
- Saved, versioned geometry independent of the original file path.

Explicitly out of scope for the first iteration:
- Multiple disconnected display regions.
- Holes inside a display region.
- Automatic recovery of real-world 3D depth from a single image.
- Guaranteed perspective recovery without calibration points or known geometry.

## Integration strategy
Keep image processing and geometry independent from OBS rendering wherever possible. Put deterministic contour extraction, simplification, validation, UV generation, and triangulation in testable geometry code. Keep Qt file selection and preview in the UI layer. Keep OBS texture sampling and mesh drawing in the renderer.

The existing manual contour capture remains available as a fallback and as a way to refine imported templates.

## Validation
Add unit tests for:
- fully opaque / fully transparent / missing-alpha inputs;
- one component and multiple components;
- concave shapes;
- tiny noise islands and transparent speckles;
- contour closure, winding, duplicate points and degeneracy;
- simplification error bounds;
- triangulation coverage and explicit UV preservation;
- geometry serialization/version migration.

The renderer must reject invalid mesh data safely and fall back without crashing OBS.