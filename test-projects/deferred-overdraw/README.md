# Deferred Overdraw

Open the project from the repository root and select the **Main** viewport.

```bash
./sdk/bin/termin_editor test-projects/deferred-overdraw/DeferredOverdraw.terminproj
```

![Player showing cyan layer coverage beside the same relief lit as satin metal](preview/comparison.png)

The two reliefs use the same mesh of 24 overlapping hexagonal plates and share
an orthographic camera. On the left, each plate adds the same translucent cyan
tint with depth writes disabled. Follow the bands from the dark rim to the
bright center to see where surfaces overlap. At 800 × 600 the coverage map
shows an average of 10.4 plates per relief pixel, reaching 24 in the center.

On the right, the plates are opaque satin metal. The G-buffer keeps the
nearest surface at each pixel. A single fullscreen pass evaluates all eight
point lights against that surface. Covering a pixel with more plates therefore
adds geometry work while its lighting calculation stays the same size.

## Inspect a frame

1. In the framegraph debugger, select **Main / Main Viewport / Main Target**.
2. Inspect the base-color and normal outputs of **Standard G-buffer**. Only the
   right relief appears. The normal output shows the facets that catch the light.
3. Inspect the output of **Deferred Lighting** to see those facets lit. The
   coverage map appears in **Forward Transparent**. Disable **Amber key** in
   the scene tree and compare the warm highlights and the G-buffer again.

For a forward comparison, disable **Layer coverage** and **Comparison legend**.
Select **Main Target** in the **Rendering** tab and switch its pipeline between **(Default)** and
**DeferredPrototype**. The camera, plates, material and lights stay the same.
Forward shading can evaluate lights for a plate that another plate later
covers. Early depth rejection, draw order and G-buffer bandwidth all affect
the resulting GPU time.

## Run the Linux player

```bash
./sdk/bin/termin_builder build linux-dev --project test-projects/deferred-overdraw
test-projects/deferred-overdraw/dist/linux/DeferredOverdraw
```
