# Offscreen draws and GPU time by pass, shown in the Kumihimo host

Date: 2026-12-26. Windows x86_64, MSVC, Release, OpenUSD 26.08 through the
existing `lookdev` runtime; NVIDIA RTX A5000. Kumihimo v0.11.0. Native
presentation scale was 1.

## Scope

The second item of [report 129's order](129-2026-12-26-kumihimo-v0110.md#suggested-order).
The present session reported its draws and GPU time by part of the frame; an
offscreen renderer, which the GPU handoff uses, reported only hulls, shadow
casters and the whole frame's time. Any offscreen or handoff host now gets
both from `OffscreenStatistics`, and the Kumihimo host shows them.

### Renderer

| Field | Content | Backends |
| --- | --- | --- |
| `draws` (`OffscreenDrawCounts`) | The scene pass's unlit, outline, opaque and transparent draw calls, triangles and pipeline binds | Vulkan, WebGPU |
| `gpu` (`OffscreenGpuTimes`) | Milliseconds of frame `gpu_frame`: uploads, shadow, slot wait, the scene pass whole and its unlit, outline, opaque, transparent and resolve parts, and copy | Vulkan |

- **Parts add up.** Uploads, shadow, slot wait, scene and copy follow one
  another from the frame's first timestamp to its last, so their sum is
  `gpu_frame_ms`, which keeps its meaning.
- **Slot wait is separate.** A handed-off frame waits on the GPU for its
  slot's last consumers. That time was, and stays, inside `gpu_frame_ms`; it
  can now be subtracted. It is the counterpart of the present session's image
  wait.
- **WebGPU** counts draws but times nothing: its offscreen renderer writes no
  timestamps, as before.

### Kumihimo host

- **Timing:** the GPU table lists the twelve rows (the parts, `work`, which is
  the frame without its slot wait, and `frame`). `transp.` is shortened to fit
  the default sidebar.
- **Draws:** draw calls whole and by part, triangles and pipeline binds.
- **Long tables:** the joint and weight tables keep their header in view while
  their rows scroll, which report 129 listed as a limit. It is a sticky
  `header_row` part in the theme.
- **Fixed:** changing the MSAA count under the handoff path added a 0 ms
  sample to the GPU table, because the new renderer had timed no frame yet.

## Commands and results

```powershell
ost build --profile lookdev --intent kumihimo-usd --jobs auto
ost build --profile lookdev --intent viewport-usd --jobs auto
ost build --intent webgpu --jobs auto
ctest --test-dir build/<target> -j 6
```

| Suite | Result |
| --- | --- |
| `kumihimo-usd` | 42 of 42 passed |
| `viewport-usd` | 75 of 75 passed |
| `webgpu` | 53 of 53 passed |

New checks:

- **Handoff test:** the parts add up to the frame and the scene's parts to the
  scene; a handed-off frame and a readback frame of the same scene count the
  same draws.
- **WebGPU parity:** both backends count the same draws by part, triangles and
  hulls, in all 88 scene cases.
- **Panel:** a 300-joint table scrolled to its end keeps its header at the top,
  and the last row lies whole under it.
- **Host smokes, 1x and 4x:** the scene pass's draws are counted, and every GPU
  row has as many samples as the frame's.

AliciaSolid (outside the repository) was opened in the host to look at the
GPU table, the Draws rows and the joint table scrolled by the wheel.

### Cost of the timestamps

A timed frame writes ten timestamps instead of two. The host of report 130 and
this one ran alternately, three times each, on AliciaSolid as MToon
(`--measure`, 1600 x 900 window, 4x, 600 frames after 60). Ranges of the
medians, in milliseconds:

| Path | Quantity | Report 130 | Here |
| --- | --- | --- | --- |
| Readback | GPU frame | 0.563–0.565 | 0.563–0.569 |
| Readback | Render call | 1.29–1.33 | 1.27–1.37 |
| Handoff | GPU frame | 0.198–0.241 | 0.200–0.247 |
| Handoff | Render call | 0.193–0.207 | 0.194–0.218 |

The ranges overlap throughout; no cost was found beyond the noise.

## Limits

- The timestamps lie between commands, not barriers. A GPU that overlaps the
  parts' work attributes it to the part that ends later, as in the present
  session.
- No measured scene made the slot wait long, so only its place in the sum is
  checked.
- With the arrow keys, a row reached upward in a long table can lie under the
  fixed header, as Kumihimo's guide notes.
- Other GPUs, other platforms and other native scales were not exercised.

Next in report 129's order are the checkerboard background and the key
bindings, which the host can add alone.
