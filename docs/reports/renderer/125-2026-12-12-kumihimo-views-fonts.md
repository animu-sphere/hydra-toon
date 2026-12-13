# Kumihimo host UI in views, with a label face

> Later: [report 126](126-2026-12-13-kumihimo-v080.md) moves the host to Kumihimo v0.8.0, replacing the HarfBuzz/FreeType label face with the builtin Inter and JetBrains Mono and the tabs with the native window's sections.

Date: 2026-12-12. Windows x86_64, MSVC 14.51.36231, Release, OpenUSD 26.08
through the existing `lookdev` runtime; NVIDIA RTX A5000, Vulkan driver value
2504261632; `slangc` from Vulkan SDK 1.4.350.0; `ost` 0.23.21. Kumihimo
v0.7.0 at `88c4419b6321faf46e0fe7212ba23887de6a6cbb`, as in
[report 124](124-2026-12-12-kumihimo-v070.md). HarfBuzz 10.2.0 (port version 3)
and FreeType 2.13.3 came from a vcpkg classic-mode `x64-windows` tree. Native
presentation scale was 1.

## Scope

The opt-in, non-installed Kumihimo host now has a UI written in `.kumihimo`
views. It follows `toon-viewport`'s ImGui Telemetry window section by section.
Numbers and attribute names use a real face; the title keeps Kumihimo's
placeholder look.

| Before | After |
| --- | --- |
| C++ composition (`authoring::Session`, `PointerDispatcher`, `ScrollbarDispatcher`, two-pass layout) | `views/workspace.kumihimo` and `views/sections.kumihimo` mounted in `authoring::Runtime`, which owns focus, capture, scroll, split and dispatch |
| Grid statistics, Stack toolbar | Rows of label/value components with a fixed label column; a toolbar positioned absolutely by the host's style sheet |
| Placeholder ASCII text only | Composite shaper: FontId 1 to Kumihimo's HarfBuzz/FreeType `FontShaper` (Noto Sans), FontId 0 to the placeholder shaper |
| Frame, timing and handoff labels | View, Lighting and Statistics tabs; their controls drive the next frame's `DrawList` |

The views are embedded into the new `toon-kumihimo-panel` static library at
build time (`cmake/ToonEmbedViews.cmake`). `--views DIR` loads them from a
folder instead. The panel registers every name a view reads, binds or requests
as a Runtime state or command. Its style sheet stays in C++, because views
cannot yet express a font, position, border, corner radius or overflow.

### Sections against the native viewport

| Native Telemetry section | Here |
| --- | --- |
| Frame line, interval plot | Always-visible frame summary under the title; Statistics tab `LinePlot` of the last 120 intervals |
| Outlines, Shadows, MMD self-shadow, MMD morph tints | View tab checkboxes |
| Shadow views: resolution, depth/normal bias, filter radius, reset | View tab: a Dropdown, three Sliders (step 0.25) and Reset, with views/texels/memory statistics |
| Lighting and material: scene lights, direct/ambient, material view, reset | Lighting tab: a checkbox, two Sliders (0–4), a material-view Dropdown and Reset |
| Draws, Uploads, Session | Statistics tab; uploads list last frame and session per kind |
| Open File, MSAA radio, Background, Key direction, Animation, Morphs, Materials, Avatar runtime, Skeleton, timing tables, shadow-view images | Not ported |

The renderer's defaults equal the panel's initial values, so the first frame
draws as before. The settings are copied into `draws_` every frame. The handoff,
comparison code and the renderer are unchanged.

### Label face

`TOON_KUMIHIMO_FONTS` (default on) builds Kumihimo's fonts module.
Kumihimo itself requires exactly HarfBuzz 10.2.0 and FreeType 2.13.3.
Configure finds them through `CMAKE_PREFIX_PATH`, or under the vcpkg root named
by `VCPKG_ROOT`, which the configure caches as `TOON_VCPKG_ROOT`. `ost` runs
later configures in a clean environment, so the environment variable alone
did not reach them. vcpkg's package files also need `VCPKG_INSTALLED_DIR` and
`VCPKG_TARGET_TRIPLET`, which its toolchain would set; the function sets them
in its own scope.

The style sheet gives the classes `attribute` and `value` the label face.
Statistics, scene, device, mode, the frame summary, checkboxes, sliders,
dropdowns and the plot carry these classes. The title, headings, tabs,
buttons, path and help text stay in the placeholder face.

The Vulkan renderer draws a run with a real face only after
`prepare_glyph_atlas` lowers it to atlas images. That call lowers every run,
including the placeholder runs the context draws itself. `Text::Prepare`
therefore swaps each placeholder run for a stand-in image before the call and
swaps it back afterwards; Kumihimo #385 asks for a pass-through. The host
uploads the atlas pages each frame (white RGB, coverage in alpha, UNORM,
linear sampler, straight alpha) to images bound from handle 2^32 up, after the
scene upload. One frame in flight lets a page be rewritten each frame.
`max_images` is 48.

The fonts module's DLLs are copied beside the host and the panel test from
the directory next to each import library. `$<TARGET_RUNTIME_DLLS>` was tried
first and dropped. vcpkg's `harfbuzz` target is `UNKNOWN`, so the genex missed
it, and the loader picked up an unrelated `harfbuzz.dll` from `PATH`. The
genex also copied OpenUSD's DLLs beside the executable. OpenUSD's plugin
registry then failed to find its plugins and stopped the process in
`ArchDebuggerTrap` (`0x80000003`) before the first frame.

`--font FILE|none` overrides the face. The default is Kumihimo's Noto Sans
Regular fixture, copied with its OFL 1.1 licence to `kumihimo-fonts/`. With no
font, every label uses the placeholder face.

### Host contract adjustments

- Dropdown option keys must be command-ID segments. The resolution keys are
  `r512` to `r4096`, and the material view uses `base_color`.
- The panel cancels a press on resize with the last dispatched event's
  timestamp, because the Runtime rejects a timestamp that goes backwards.
- The panel test walks focus to a target ID (`Panel::focused()`), not a fixed
  number of Tab steps, because the View tab adds controls to the order. Its
  scroll checks measure the always-present help text.

## Commands and results

From the repository root:

```powershell
$env:VCPKG_ROOT = '<vcpkg root>'   # first configure only
ost build --profile lookdev --intent kumihimo-usd --jobs auto
ost test --profile lookdev --intent kumihimo-usd
```

All 42 CTests passed, without skips, and the build reported no warnings from
the host or Kumihimo. A separate configure with `TOON_KUMIHIMO_FONTS=OFF`
built the host and the panel test without HarfBuzz or FreeType, and its three
`toon-kumihimo-*` tests passed.

| Check | Evidence |
| --- | --- |
| `toon-kumihimo-panel` | Report 124's contract on the Runtime panel, run once with Noto Sans and once without a font: telemetry repaints during a held press, plus divider drag, keys and Home at the four logical scales. The thumb press, drag, snapshot survival, key steps and clamp hold as before; focus reveal reaches Switch, and Tab reaches the toolbar |
| `toon-kumihimo-host-smoke` | 4x MSAA, seven captures, maximum sRGB channel difference 1 (99.94–99.97 % exact), zero validation messages |
| `toon-kumihimo-host-smoke-1x` | 1x MSAA, seven captures, all exact, zero validation messages |

The first 4x capture shows the following. The title, "Lookdev viewport", tabs
and buttons are in placeholder glyphs; the scene name, device, mode and frame
summary are in Noto Sans; the View tab's checkboxes are in Noto Sans. For
inspection only, a temporary build selected each tab first and was captured
at 900 x 700 and 900 x 1000. It showed the following:

- The Lighting tab's sliders and dropdown.
- The Statistics plot, inside the Inspector once its area was narrowed to 200
  units, with Noto Sans axis labels.
- Label/value rows, and the uploads table in three aligned columns.
- The View tab's shadow statistics, Dropdown and Sliders in Noto Sans.

The measurement mode, run as in report 124 with `--frames 8 --warmup 4`,
completed both paths. The scene product was 332 x 360 in the 640 x 360 window,
because the Inspector's initial size is 300 units. Readback was 956,160
bytes/frame and handoff zero.

## Upstream issues

Elements and features the remaining sections need were filed on
`animu-sphere/kumihimo`, each with this host as its consumer:

| Issue | Request |
| --- | --- |
| #378 | Grid and Stack in views |
| #379 | Accordion (collapsible sections) in views |
| #380 | Table in views |
| #381 | RadioGroup in views |
| #382 | ColorPicker in views |
| #383 | NumberInput and a compact vector editor in views |
| #384 | Fonts, positioning, borders and named styles from views |
| #385 | `prepare_glyph_atlas` passing placeholder-face runs through |
| #386 | ExternalTextureView in views |
| #387 | Control markers and values as separately stylable parts |

## Limits

- The Inspector uses tabs where the native window has collapsing headers, and
  the sections in the table above marked as not ported are absent.
- Checkbox and Dropdown markers are text (`[x]`, `[+]`). In the placeholder
  face they look boxed, which is one reason the controls use the label face.
- Native DPI other than scale 1 and other GPUs or platforms were not
  exercised. The four-scale coverage is window-free.
- The smoke expects the Inspector to overflow at 640 x 360, so a taller first
  tab would remove the scrollbar it drives.
