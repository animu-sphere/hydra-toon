# Shadow view images in the Kumihimo host

Date: 2026-12-26. Windows x86_64, MSVC, Release, OpenUSD 26.08 through the
existing `lookdev` runtime; NVIDIA RTX A5000. Kumihimo v0.11.0. Native
presentation scale was 1.

## Scope

Stage 2 of
[GPU handoff policy §13](../../design/GPU_HANDOFF_POLICY.md#13-shadow-view-previews),
which completes it, and the fourth item of
[report 129's order](129-2026-12-26-kumihimo-v0110.md#suggested-order). The
renderer's part is [report 133](133-2026-12-26-shadow-preview-handoff.md); no
renderer code changed here, and neither did Kumihimo.

- **Shadow views section:** each view is shown as a square 180 logical units
  on a side, as in the native viewport, with a label under it: its place in
  the light order and whether it is the camera key, a directional light or a
  spot light. The squares wrap, so two fit side by side in a wider Inspector.
- **Binding:** a slot's preview image is one Kumihimo image, bound once and
  unbound with the slot's product. Each square shows its quarter through its
  own `ExternalTextureView`.
- **Request:** previews are asked for only while the section is open and the
  UI is shown.
- **Readback path:** a note says that the images need the GPU handoff.
- **Timing:** the GPU table has a `previews` row, so its parts add up again.
  `--measure` writes `gpu_shadow_previews_ms`.

## Commands and results

```powershell
ost build --profile lookdev --intent kumihimo-usd --jobs auto
ctest --test-dir build/<target> -j 6
```

`kumihimo-usd`: 42 of 42 passed, the host smokes with no validation messages.
The other suites were not run, as only the Kumihimo host changed.

New checks:

- **Panel:** four tiles are square, labelled and painted from their own
  quarters of one image; a closed section and a hidden Inspector ask for
  none; the readback path shows the note.
- **Host smokes, 1x and 4x:** the presented tile is grey and shows casters;
  no previews are drawn with the section closed or the UI hidden, and they
  come back after.

### Beside the native viewport

AliciaSolid (outside the repository) was opened in both hosts at the same
scene extent, alone and with two directional lights and a spot added. Every
view shows the same picture in both: order, orientation and grey.

Two of the tiles were compared pixel by pixel from screenshots, 32,400 pixels
each:

| View | Equal | Within 3 steps | Mean difference |
| --- | --- | --- | --- |
| Camera key | 90.1% | 98.4% | 0.90 |
| Directional light | 91.5% | 98.5% | 0.87 |

They cannot be identical: the native preview takes 180 texels straight from
the 2,048 of the map, the handed-off one goes through 256.

### Cost

The host built before §13 (`5c7c031`) and this one ran alternately, three
times each, on AliciaSolid with the three lights (`--measure`, 1600 x 900
window, 4x, 500 frames after 60). Ranges of the medians on the handoff path,
in milliseconds:

| Shadow views section | Quantity | Before §13 | Here |
| --- | --- | --- | --- |
| Closed, previews off | GPU frame | 0.350–0.353 | 0.349–0.354 |
| Closed, previews off | Render call | 0.079–0.080 | 0.081 |
| Closed, previews off | Inspector update | 0.508–0.516 | 0.518–0.524 |
| Open, three previews | GPU frame | 0.341–0.350 | 0.360–0.381 |
| Open, three previews | of which previews | – | 0.007–0.008 |
| Open, three previews | Render call | 0.080–0.081 | 0.084 |
| Open, three previews | Inspector update | 0.616–0.620 | 0.628–0.639 |

- **Off:** the GPU frame costs what it did. The CPU's render call and the
  Inspector update are 0.001 to 0.016 ms longer.
- **On:** the pass takes 0.008 ms. The GPU frame's medians rose by more than
  that, 0.010 to 0.040 ms. The readback path, which draws no previews, rose
  by up to 0.034 ms in the same runs, so most of the rise is not the pass.
- **Memory:** 1 MiB of texels a slot, 3 MiB for the ring, by the image's
  extent; it was not measured.

## Limits

- A spot light's view is mostly near white, as decided in HOST-Q6.
- The tiles' content is checked against computed depths by the handoff test
  (report 133), not again in the host.
- Other native scales, GPUs and platforms were not exercised.

Of report 129's order, only the avatar runtime is left. It needs the external
provider packages.
