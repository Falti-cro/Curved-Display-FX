# Curved Display FX — geometry model

## Goal
Map one OBS source onto a user-defined curved display. The user creates the studio/background scene; this component defines only the shape of the filtered source. It must not assume a fixed studio layout, aspect ratio, curve direction, or symmetry.

## First model: four cubic Bezier boundaries
The surface has four independent cubic Bezier boundaries:
- **Top:** top-left to top-right
- **Right:** top-right to bottom-right
- **Bottom:** bottom-left to bottom-right
- **Left:** top-left to bottom-left

Each boundary has two shared endpoint anchors and two interior control handles. The four curves form a Coons patch. The resulting surface follows all four boundary curves exactly and interpolates the interior smoothly.

The model uses normalized output coordinates, independent of source pixel dimensions and OBS preview size.

## Why four boundaries
Two horizontal curves alone cannot independently describe curved or tapered left/right edges. Four boundaries allow symmetric or asymmetric top/bottom curvature, independently shaped sides, tapered/skewed displays, and panoramic proportions. A conventional cylindrical screen is one configuration of this more general surface.

## Direct manipulation
The eventual editor should expose four corner anchors and two yellow control handles per boundary (eight handles total), plus optional symmetry constraints. Numeric controls edit the same underlying values; they are not a competing geometry system.

## Mapping
For normalized source coordinates (u, v), the Coons patch evaluates a destination point (x, y). The renderer will tessellate the unit square into triangles and map source texture coordinates to those destination points.

This component defines geometry only. It does not yet change the OBS renderer, projection, texture capture, colour-space handling, or supersampling path.

## Validation
The model rejects non-finite control points and boundaries whose shared corner endpoints do not coincide. Tests cover the flat rectangle, exact boundary reproduction, asymmetric shaping, and invalid input.

## Deliberate first-model limitation
A cubic boundary is smooth. A mathematically sharp corner or a wall with several distinct curvature sections may eventually need piecewise-Bezier boundaries (multiple cubic segments). This is a flexible first foundation, not a claim that every architectural surface is already represented.
