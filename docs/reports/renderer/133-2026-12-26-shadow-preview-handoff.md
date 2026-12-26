# Shadow view previews handed off with the product, stage 1

Date: 2026-12-26. Windows x86_64, MSVC, Release; NVIDIA RTX A5000, with
validation and synchronization validation on the host's instance.

> Stage 2, the Kumihimo host's images and the measured cost, is
> [report 134](134-2026-12-26-kumihimo-shadow-views.md).

## Scope

Stage 1 of
[GPU handoff policy §13](../../design/GPU_HANDOFF_POLICY.md#13-shadow-view-previews):
the Vulkan renderer's pass and descriptor, and the reference consumer's
checks. No host shows the previews yet; that is stage 2.

- **Request:** `HandoffRenderer::SetShadowPreviews` switches previews between
  render calls. The pass's pipeline is made the first time they are turned
  on, and a slot's image the first time a frame draws previews into it.
- **Size:** `HandoffOptions::shadow_preview_size`, 128 to 512 texels a tile,
  256 by default.
- **Descriptor:** `HandoffImage::shadow_previews` carries the image and view,
  the tile size, the count, and each view's light, projection and depth range.
- **Synchronization:** the preview image is made an attachment in the
  product's barrier and handed to consumers in the product's last one. No
  semaphore, value or release was added.
- **Statistics:** `OffscreenGpuTimes::shadow_previews` is a new part of the
  frame's GPU time. `HandoffStatistics` counts frames with previews and the
  images created.

`HandoffImage`, `HandoffOptions`, `SceneShaders` and the statistics gained
members, so code that uses these headers must be rebuilt.

## Commands and results

```powershell
ost build --profile lookdev --intent kumihimo-usd --jobs auto
ost build --profile lookdev --intent viewport-usd --jobs auto
ost build --intent webgpu --jobs auto
ctest --test-dir build/<target> -j 4
```

| Suite | Result |
| --- | --- |
| `kumihimo-usd` | 42 of 42 passed |
| `viewport-usd` | 75 of 75 passed |
| `webgpu` | 53 of 53 passed |

`toon-handoff-gpu` gained the preview checks. Its scene is a wall and two
off-axis squares at known depths, under up to two directional lights and a
spot. At 1x and 4x, with tiles of 128, 256, 300 and 512 texels:

- **Depths.** Every tile is compared with the depth computed on the CPU from
  the core's `ShadowView`, except texels at a plane's edge. The greatest
  difference was 0.56 of an 8-bit step, and 0.87 at 300 texels, whose nearest
  texel can fall on a boundary between two of the map's.
- **Identity.** Each tile names its light, projection and depth range. Tiles
  without a view are transparent.
- **Product.** The consumer's composite and the capture are byte-identical
  with previews on and off.
- **Lifetime.** A held slot's previews stay unchanged while other slots are
  drawn, the shadow map is rebuilt at 512 and 1,024 texels, one to three
  lights cast, and the extent changes.
- **Off.** Nothing is allocated before previews are asked for, and nothing is
  drawn after they are turned off or in a frame without a shadow view.
- **Refusals.** Sizes outside 128 to 512, and a request without the pass's
  shaders, after which frames go on.
- **GPU time.** The parts, the previews' included, add up to the frame.

There were no validation messages.

The expected depth includes the caster pass's rasterizer bias, one texel's
slope, because the map stores it. A first version that left out the bias and
the position of the sampled texel was 1.002 steps off at one texel.

The depth check was itself checked with three altered shaders: without the
vertical flip, mirrored, and with the grey raised to the power 1.02. Each
failed it.

## Limits

- The cost of previews, and of a frame with them off, is not measured. The
  test prints the pass's GPU time, but on an idle GPU under validation.
  Stage 2 measures both in the Kumihimo host.
- The Kumihimo host's GPU table has no row for the previews yet. It never
  turns them on, so its rows still add up to within the empty pass's time.
- Other GPUs and platforms were not exercised.
