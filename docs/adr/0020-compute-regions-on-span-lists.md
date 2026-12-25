# 20. Compute regions on span lists

Status: accepted. Recorded 2026-12-25 from comments in the code.

## Context

The Mac region format is compact but awkward to combine.

## Decision

Regions are converted to sorted boundary lists per row, combined there and converted back.

- `hr_init` (`runtime/qd_region.c`): Regions are converted between the Mac inversion-point format and per-row span lists.
- `hr_inset_axis` (`runtime/qd_region.c`): Along one axis, (h, v) being its unit vector: shrinking by n keeps the points that all copies shifted by -n..n share, and growing takes every point of any copy. r always covers the shifts -k..k, so each step can move it by up to 2k + 1.
- `hr_map` (`runtime/qd_region.c`): Map a region pointwise from srcRect to dstRect. Destination pixels are inverse mapped so shrinking and enlarging a region agrees with quickdraw's MapRgn/MapPoly (a mapped pixel is covered when the source coordinate it samples lies inside the source region). The output range is derived from the input bounding box mapped through the transform, so parts of the region outside srcRect are mapped proportionally instead of being clipped to dstRect.
- `hr_to_mac_checked` (`runtime/qd_region.c`): Encode a region like hr_to_mac, but fail without touching the handle when the encoded region would exceed the 32767-byte Mac region limit (rgnTooBigErr in BitMapToRegion).
- `inset_axis_has` (`tests/runtime_quickdraw_test.c`): The definition: a point stays inside when everything within (dh, dv) of it was inside, and with negative distances it joins when anything within reach was inside.

## Consequences

Results are pixel-exact for any shape. Only the encoded form has the 32767-byte limit.
