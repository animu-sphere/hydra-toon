# Checkerboard background and key bindings in the Kumihimo host

Date: 2026-12-26. Windows x86_64, MSVC, Release, OpenUSD 26.08 through the
existing `lookdev` runtime; NVIDIA RTX A5000. Kumihimo v0.11.0. Native
presentation scale was 1.

## Scope

The third item of [report 129's order](129-2026-12-26-kumihimo-v0110.md#suggested-order):
the last features of `toon-viewport` that the host could add alone. No
renderer code changed; the host has a shader of its own,
`shaders/present/checkerboard.slang`.

- **Checkerboard:** the Background section has a checkbox and, while it is on,
  the alternate colour and the cell size (1 to 128 pixels). The host draws the
  pattern into the scene pane's pixels before Kumihimo blends the premultiplied
  scene over it. Cells start at the pane's top-left corner and are in physical
  pixels.
- **Keys:**

| Key | Operation |
| --- | --- |
| F | Frame the scene's current bounds |
| R | Reset the camera, as the toolbar button does |
| O | Hide or show the UI; the scene fills the window while hidden |
| P | Capture the scene |
| 1 / 2 / 4 / 8 | Set the MSAA count |

The keys are ignored with Ctrl held, and while a text field has the focus.
Space still switches the presentation path; in `toon-viewport` it plays.

- **Hidden UI:** the bones are not drawn while hidden. Showing the UI again
  restores the Inspector's scroll offset.
- **Capture:** `toon-kumihimo-N.ppm` in the working directory, never replacing
  an existing file. It holds the scene over its background at the pane's
  extent, without the UI or the bones. The Inspector shows the file's name or
  why writing failed.

## Commands and results

```powershell
ost build --profile lookdev --intent kumihimo-usd --jobs auto
ctest --test-dir build/<target> -j 6
```

`kumihimo-usd`: 42 of 42 passed. The other suites were not run: apart from
the new shader file, only the host's own code changed.

The host smokes compare the presented window with the CPU composite of the
same product, both paths under validation with no messages. Exact pixels, with
the largest difference in 8-bit steps:

| Step | 1x | 4x |
| --- | --- | --- |
| Checkerboard, handoff | 48,974 of 48,974 (0) | 48,654 of 48,974 (1) |
| Checkerboard, readback | 48,974 of 48,974 (0) | 48,654 of 48,974 (1) |
| UI hidden, whole window | 129,600 of 129,600 (0) | 129,266 of 129,600 (1) |
| UI shown again | 48,974 of 48,974 (0) | 48,974 of 48,974 (0) |

They also press P on both paths and compare each file with the window (at
most 1 step), F and R after a camera move, and the digit keys. The window-free panel
test covers the background controls, the CPU checkerboard and hiding the UI.

AliciaSolid (outside the repository) was opened in the host to look at the
checkerboard and its controls, a capture, and the UI hidden and shown by O.

## Limits

- Captures are PPM and opaque. The native viewport's foreground PNG with alpha
  is not ported.
- Other native scales, GPUs and platforms were not exercised.

What remains of report 129's order needs more than the host: the shadow view
images a decision in the GPU handoff policy, the avatar runtime its provider
packages.
