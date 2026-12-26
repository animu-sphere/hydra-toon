# Building and testing

Every command on this page has been run in this repository; the latest run is
[renderer report 01](../reports/renderer/01-2026-09-26-phase0-mesh-camera.md).
What each build contains is
[PROJECT_LAYOUT.md §5](../architecture/PROJECT_LAYOUT.md#5-build-intents-and-runtime-profiles),
and what it was measured on is
[SUPPORTED_CONFIGURATIONS.md](../reference/SUPPORTED_CONFIGURATIONS.md).

## Prerequisites

- A Vulkan SDK that provides Vulkan 1.3 and `slangc` (bundled from 1.3.296).
  Without it the build still succeeds, and the GPU checks report `SKIP`.
- CMake 3.24 or newer, Ninja, and a C++20 compiler. On Windows, `ost` loads
  the MSVC environment itself; for plain CMake, use a developer shell with the
  compiler on `PATH`.

## Plain CMake — no OpenUSD

From the repository root, build and run the default tests:

```sh
cmake -S . -B build/plain-cmake -G Ninja
cmake --build build/plain-cmake
ctest --test-dir build/plain-cmake --output-on-failure
```

The options are `TOON_ENABLE_VULKAN` (default `ON`), `TOON_ENABLE_HYDRA2`,
`TOON_ENABLE_VIEWPORT` and `TOON_BUILD_TESTS` (default `ON`). Plain CMake does
not require `ost`; optional adapters need their own dependencies. A plain-CMake
tree can be validated with `ost validate --build-dir build/plain-cmake`, which
does not claim `ost` built it.

## OpenStrata — no OpenUSD

With `ost` 0.23.8 or newer (`ost --version`), run:

```sh
ost build --check
ost build --jobs auto
ost test
ost validate
```

`ost build` runs `toon-headless`, which renders the bootstrap triangle scene
1,000 times on one persistent renderer and writes `build/<target>/renderer-report.json`. `ost validate` reads
it; the Hydra assertions are `SKIP` in this build by design.
`renderer.install_tree` is `SKIP` after `ost build` and passes once `ost test`
has run `toon-renderer-install-tree`, which installs the project, runs the
installed `toon-headless --install-tree` and merges its verdict into the
report.

## The WebGPU backend

The `webgpu` intent builds the WebGPU backend on Dawn
([WebGPU policy](../design/WEBGPU_POLICY.md)), Windows only, without OpenUSD:

```sh
ost build --intent webgpu --jobs auto
ost test --intent webgpu
```

Configuring downloads two pinned releases into the build tree, about 150 MB:
Dawn's Windows archive, which provides the static library and the `tint`
that checks every generated WGSL module during the build, and DXC, whose
`dxcompiler.dll` is copied beside each executable that links the backend.
`FETCHCONTENT_SOURCE_DIR_DAWN` and `FETCHCONTENT_SOURCE_DIR_DXC` may name
extracted copies of the same archives. Plain CMake takes
`-DTOON_ENABLE_WEBGPU=ON`. The build still writes the Vulkan report; the
WebGPU evidence run is

```sh
build/cy2026-windows-x86_64-py313-core--webgpu/adapters/headless/toon-headless --backend webgpu --report webgpu-report.json
```

with `--webgpu-adapter vulkan` for Dawn's Vulkan adapter instead of
Direct3D 12. Its report names the adapter in `device.api_version`. The
CTests `toon-headless-webgpu`, `toon-preview-surface-webgpu` and
`toon-webgpu-parity` run the evidence, the PreviewSurface GPU checks and the
Vulkan/WebGPU parity scenes; the last writes
`validation/webgpu-parity.json` and, under `validation/webgpu-parity/`, each
scene's two images and their difference.

The intent also builds the viewport, which presents through the WebGPU
backend when asked:

```sh
build/cy2026-windows-x86_64-py313-core--webgpu/adapters/viewport/toon-viewport --backend webgpu
```

`--webgpu-adapter vulkan` selects Dawn's Vulkan adapter here too. Without
Hydra in the intent it draws the bootstrap scene; the `toon-viewport-webgpu-*`
CTests present, capture and compare its image with the Vulkan session's.

The `webgpu-usd` intent adds the Hydra adapter, so the WebGPU viewport opens
USD stages beside the Vulkan session from one tree:

```sh
ost build --profile lookdev --intent webgpu-usd --jobs auto
ost test --profile lookdev --intent webgpu-usd
```

Its tree adds `toon-viewport-webgpu-shadow-cost-1` and `-4` and the
`toon-viewport-webgpu-usd-parity-*` CTests, which run
`adapters/viewport/tests/check_webgpu_usd_parity.py` on six committed stages.
The script draws a stage on both backends at 1x and 4x over both
backgrounds, requires equal scene, upload, draw, hull and shadow-view
statistics, compares the presented image and the foreground PNG in linear
8-bit steps and writes a JSON record; `--max` and `--over-one` set its
limits, and arguments after `--` go to both viewports, so

```sh
python adapters/viewport/tests/check_webgpu_usd_parity.py --viewport <toon-viewport>   --scene <stage.usda> --output <dir>/<name> -- --time 1
```

compares any stage, with its plugins on `PXR_PLUGINPATH_NAME`
([report 94](../reports/renderer/94-2026-10-25-webgpu-acceptance.md)).

## The Hydra adapter

The adapter needs a real OpenUSD imaging runtime. This repository is measured
with OpenStrata's canonical OpenUSD 26.08 `lookdev` runtime, which includes
`usdview`, pulled by digest:

```sh
ost artifact pull oci://ghcr.io/animu-sphere/openstrata-runtime-cy2026-lookdev@sha256:b840ed4690aa39d4582bc03c0a09fa7bab717216635b55a4eb718482dbfb196b \
    --expect-artifact sha256:b982656c07dd9147973e3c7197d9b050ee48dd1ac291988f7e6025c76c4a785b
ost runtime pull cy2026 --profile lookdev \
    --from-artifact sha256:b982656c07dd9147973e3c7197d9b050ee48dd1ac291988f7e6025c76c4a785b
ost runtime validate cy2026 --profile lookdev
```

That is the Windows x86_64 leaf; the Linux leaf's digests are in OpenStrata's
[v0.23.11 verification report](https://github.com/animu-sphere/open-strata/blob/main/docs/reports/2026-09-26-v0.23.11-renderer-formations.md#canonical-runtime-evidence),
and its
[adoption guide](https://github.com/animu-sphere/open-strata/blob/main/docs/guides/adopt-a-renderer-project.md#2-adopt-a-digest-pinned-runtime)
covers adopting other runtimes. `ost runtime list` shows what is already in
the local store.

```sh
ost build --profile lookdev --intent hydra --jobs auto
ost test --profile lookdev --intent hydra
ost validate --profile lookdev --intent hydra
```

`ost test` includes `toon-renderer-usdview-host`, which opens `testusdview`
on the installed smoke scene for a few seconds and keeps
`usdview-first-frame.png` and `usdview-stable-update.png` under
`build/<target>--hydra/adapters/hydra2/usdview-install/`.

`ost` pins the `core` runtime in `strata.lock` and the `lookdev` one in
`strata.openstrata-cy2026-<os>-<arch>-py313-lookdev.lock`; a `lookdev` build
leaves `strata.lock` alone. Both files are local and ignored by Git.

`ost package --profile lookdev --intent hydra` packages the adapter's build
as a `renderer` component, which an OpenStrata Formation composes into a
`usdview` session
([renderer report 06](../reports/renderer/06-2026-09-27-vrm-formation.md)).

`ost renderer view` opens `usdview` interactively on the same install. It has
not been run in this repository yet.

## The VRM host session

[`formations/vrm-host-session/`](../../formations/vrm-host-session/) is the
`usdview` session that draws a VRM stage with MToon: the `lookdev` runtime
above, `usd-vrm-plugins`' `vrmImaging` and this repository's published `toon`
package, each pinned by digest. Nothing is built. On Windows x86_64, with the
runtime pulled as above and a host Python 3.13:

```sh
ost artifact pull oci://ghcr.io/animu-sphere/usd-vrm-plugins@sha256:84dbb7e550c55d249798f7288066de3589c383a75a35a6268328a497f147dda8     --expect-artifact sha256:894fd616f1414d5b393ff0d50abbf7ef18cb603562133c72e642493b48f71667
ost artifact pull oci://ghcr.io/animu-sphere/hydra-toon@sha256:4579bc6100f3bb6ab3c79892c21f7cee7db28bea5489f2d0ba795ffb89d63d3b     --expect-artifact sha256:5a511f9cea070c8f2ca843a617b65cdb63dbedd22c08fbabc48767bda8044163
cd formations/vrm-host-session
ost formation doctor formation.toml
ost formation run formation.toml
```

The published v0.8.0 package is verified on the RTX A5000 in
[renderer report 115](../reports/renderer/115-2026-10-31-published-v080.md).
The declared command opens `testusdview` on the committed
`material-probe.usda` and asserts that its VRM material selected MToon; it
fails if `vrmImaging` is missing. To draw an avatar instead, override the
command and give the avatar's MToon material count:

```sh
TOON_EXPECT_MTOON=12 ost formation run formation.toml --     testusdview <avatar.usdz> --renderer Toon --testScript vrm_material_check.py
```

Hydra does not carry a stage's `metersPerUnit`, so a stage whose unit is
not the metre states it through the render setting `toon:metersPerUnit`, 1
by default; MToon's world-coordinates outline width is in metres, and this
setting turns it into the stage's units. In a `testusdview` script,
`appController._stageView.SetRendererSetting("toon:metersPerUnit", 0.01)`
sets it for a stage of centimetres
([renderer report 17](../reports/renderer/17-2026-09-28-outline-meters-per-unit.md)).

UV animation uses seconds. The standalone viewport converts its selected
USD time code by the stage's `timeCodesPerSecond` automatically. In a
`usdview` host, supply the same value through the renderer setting
`toon:timeSeconds` when selecting a USD time; without it UV animation stays
at time zero. A time update rewrites no material slot. The controlled
viewport comparison and remaining MToon texture checks are recorded in
[renderer report 25](../reports/renderer/25-2026-09-30-mtoon-rest.md).

`TOON_HYDRA_EVIDENCE` and `TOON_HYDRA_IMAGE` keep the frame evidence and the
image; unset, they go to a temporary directory the check prints
([renderer report 13](../reports/renderer/13-2026-09-28-host-session-formation.md)).

usdSkelImaging hides a skinned mesh's authored normals from Hydra unless
`USDSKELIMAGING_ENABLE_NORMAL_COMPUTATIONS=1` is set before the stage is
imaged, and `hdToon` then derives smooth normals per mesh. On an avatar
split into several meshes, such as bangs whose tips are a separate Blend
mesh, those differ where the meshes meet and show as a line. Set it in the
session's environment for the authored normals; the published v0.1.0 `toon`
package reads none, so this needs a later one:

```sh
USDSKELIMAGING_ENABLE_NORMAL_COMPUTATIONS=1 ost formation run formation.toml --     usdview <avatar.usdz> --renderer Toon
```

The setting is process-wide, so Storm in the same session reads it too. The
standalone viewport sets it itself ([renderer report 20](../reports/renderer/20-2026-09-28-authored-normals.md)).

## The standalone viewport

```sh
ost renderer viewport -- --frames 8 --hidden
ost validate --intent renderer-viewport
```

The first run fetches GLFW and Dear ImGui. Omit the arguments after `--` for an interactive
window. `--samples N` sets the MSAA samples per pixel, 4 by default; 1 turns
anti-aliasing off. In a Hydra host, the render setting `toon:msaaSamples`
does the same. The viewport builds its own tree, `build/<target>--renderer-viewport`,
and `ost validate --intent renderer-viewport` validates that tree and its
launch record.

Left drag orbits, a middle or Shift+left drag pans. Holding the right button
and dragging right zooms in; dragging left zooms out. The wheel dollies;
F frames the scene and R returns to the last framing.
`--screenshot <file.ppm>` writes the last of `--frames N` frames, and P
writes the next frame to `toon-viewport-<n>.ppm`. The keys 1, 2, 4 and 8
set the MSAA samples per pixel while the viewport runs; the title shows the
count, and `--samples N` sets the first.

For repeatable close-ups, `--camera-pan X Y` applies an initial drag in
window pixels and `--camera-dolly N` applies wheel notches, positive toward
the target. Pan is applied after startup framing, then dolly; `F`, `R` and
opening another file retain ordinary framing. Sample-count changes keep
this view. The no-Hydra presentation check used:

```sh
ost renderer viewport -- --hidden --frames 8 --vsync off \
    --camera-pan 13 -7 --camera-dolly 2
```

An overlay shows the frame interval, the CPU and GPU time of each part of
the frame, the draw calls and the uploads, as mean, p95 and max over the
last 1,024 frames; `O` hides it and `--overlay off` leaves it out. A capture
never contains it. Every run ends with a `Timing:` line per quantity. Read
GPU times with `--vsync off`: under vsync the GPU idles between frames and
times the same work several times longer
([renderer report 22](../reports/renderer/22-2026-09-30-viewport-telemetry.md)).

The Outlines checkbox or `--outlines off` omits hulls without rewriting
materials or re-uploading geometry. `Hull draws:` and the overlay count
the actual hull calls, including those in the transparent part;
`--expect-hulls N` fails when the last frame differs. Compare total GPU
`work` with outlines on and off: the GPU overlaps passes, so the first
pass that fetches geometry also carries that cost.

In a Hydra-fed viewport, expand **Morphs**, then a mesh, to inspect its
evaluated subshape weights. Drag a weight or Ctrl+click its field to enter
a value; signed weights are supported. An edit takes effect on the next
frame and holds that mesh's whole evaluated weight array while playback
continues underneath it. **Release override** resumes the latest scene
weights; **Release all overrides** does so for every mesh. Slots are indexed
renderer subshapes, including any mapped inbetweens, rather than source
expression names. No USD values are authored. The Uploads panel shows the
small morph-weight writes; the Animation panel shows Hydra sync count.
Source expression mapping and material-value controls are separate work.

Hull submission also omits meshes whose full expanded outline is outside
one of the six clip planes, using the current skinned pose. It keeps
boundary silhouettes, including a surface outside the image whose hull
reaches into it. World widths use the stage unit; screen widths include
the projection and vertex depth. The bounds are conservative for width
textures, so partially zero maps and animated UVs retain their full-width
envelope. Hulls crossing the near/far planes are retained; fully clipped
hulls are omitted before submission.

Small rigid opaque meshes can also hide hulls. One triangle must cover the
entire expanded hull, including raster margins, and its farthest depth
must be nearer than the hull's nearest depth. Unlit fallback meshes and
double-sided Opaque MToon surfaces can establish coverage; Mask, Blend,
skinned and single-sided MToon meshes cannot. The current pose, camera,
blocker transform and material are used each frame. Combined triangle
coverage and avatar self-occlusion are not tested.

`--outline-culling off` disables frustum and occlusion omission for a reference
capture; the default is `on`. Keep the time, camera and samples identical
when comparing it with `on`. `Hull draws:` counts submitted hulls after
omission, whereas the scene summary counts materials requesting a hull.
The comparison rewrites no material and changes no uploads.
[Renderer report 28](../reports/renderer/28-2026-10-04-outline-frustum.md)
records controlled colour/depth checks and representative VRM captures.
[Renderer report 29](../reports/renderer/29-2026-10-04-outline-depth-clip.md)
adds near/far-plane checks and a skinned viewport return sequence.
[Renderer report 30](../reports/renderer/30-2026-10-04-outline-occlusion.md)
adds current-frame opaque occlusion and reveal/return checks.

With `vrmImaging` registered in the runtime/plugin environment, compare
the committed depth-plane fixture at 1x/4x MSAA:

```sh
python scripts/evaluate_outline_depth.py --viewport <viewport-usd build>/adapters/viewport/toon-viewport
```

The driver checks MToon/GPU-skinning selection, hull counts, uploads,
boundary outline coverage and culling-on/off image equality. Captures,
logs and a command/hash summary go to `build/outline-depth/`, or `--output`.

With the same plugin environment, evaluate opaque occlusion at 1x/4x:

```sh
python scripts/evaluate_outline_occlusion.py --viewport <viewport-usd build>/adapters/viewport/toon-viewport
```

The driver checks every authored reveal/return pose against ordinary hull
submission, visible outline pixels, sample counts and uploads. A 33-frame
run additionally checks the returning image and pose-only updates; it
captures its final frame. Evidence goes to `build/outline-occlusion/`.

The overlay's `Lighting and material` section selects scene lighting or
the camera key, adjusts direct and ambient strength separately, and moves
the fallback key direction in view space. `Material view` shows the MToon
surface, base colour, mapped normals, incident direct light or uniform
ambient. These controls change frame values without editing material
slots. The equivalent capture options are `--lighting scene|camera`,
`--direct-strength N`, `--ambient-strength N` (both in [0, 4]), and
`--material-view surface|base|normal|direct|ambient`.

Scene lighting reads USD distant lights, sphere lights as points or spots
with ShapingAPI cones, and dome lights as uniform ambient. A scene with no
supported lights uses the camera key plus ambient; hiding all authored
lights leaves it dark. Up to 32 visible direct lights are drawn in core-id
order, with all ambient lights summed. This is basic lighting: sphere area
and normalization, dome textures, shadow colour and falloff, and light
linking are not read; shared shadows follow the
[shadow policy](../design/SHADOW_POLICY.md).
In `usdview`, point attenuation uses `toon:metersPerUnit`; the viewport
reads the stage's unit automatically. [Renderer report 26](../reports/renderer/26-2026-09-30-scene-lights.md)
records the tested controls and scene route.

### A USD stage in the viewport

For PMX/VMD with runtime-owned live physics, see
[the native MMD host](#live-mmd-physics-in-the-dedicated-viewport).

The `Skeleton` panel lists each USD skeleton's joint names, parents and
evaluated world positions in stage units. Enable `Show bones and joints` to
draw them through surfaces, and `Joint labels` for names. Selecting a joint
row highlights its marker and label. The display follows the selected USD
time, including mapped animation and missing-joint rest fallback; it does
not show external late pose overrides. Bones crossing clip planes are
clipped before projection. Diagnostics never author USD or request Hydra
sync. Closing the panel with screen display disabled stops the diagnostic
reads. `O` hides all overlays, and screenshots remain overlay-free.
Disable diagnostics when measuring the renderer's baseline motion cost.

In a build with Hydra, `Open File...` on the overlay or Ctrl+O opens the
native file chooser, including when starting on the bootstrap scene. The
filters include USD (`usd`, `usda`, `usdc`, `usdz`), VRM and PMX; the selected
file is opened through OpenUSD, so source formats require their registered
file-format plugins in the launch environment. The chooser also permits
other files supported by those plugins. A successful open frames the new
scene using its up axis and unit; cancellation keeps the scene, and a
failed open shows an error and keeps it too. Ctrl+O works with the overlay
hidden. `O` still toggles the overlay.

`--switch-file <file> --frames N`, with N at least 2, exercises the same
scene replacement halfway through a bounded run. The file-open CTests
compare its final capture with a fresh start on that scene, including a
Japanese filename, changed geometry and a failed open.

With `ost` 0.23.14 or newer, `ost renderer viewport --intent hydra` builds
the Hydra adapter and the viewport into a tree of its own,
`build/<target>--hydra--renderer-viewport`, where `--usd` draws a stage
through Hydra in the viewport's own frame loop
([renderer report 19](../reports/renderer/19-2026-09-28-hydra-fed-viewport.md)).
A VRM avatar selects MToon only with `vrmImaging` in the process, which
`--with` adds by the digest the VRM Formation pins
([`ost` report 08](../reports/ost/08-2026-09-30-v0.23.14-report-07-reverified.md)):

```sh
ost renderer viewport --intent hydra --profile lookdev \
    --with sha256:894fd616f1414d5b393ff0d50abbf7ef18cb603562133c72e642493b48f71667 \
    -- --usd <avatar.usdz>
ost validate --profile lookdev --intent hydra--renderer-viewport
```

Without `--with`, every VRM material draws as PreviewSurface. The digest
must be in the local registry: pull it as
[the VRM host session](#the-vrm-host-session) does.

To open an interactive USD-capable viewport without naming an asset:

```sh
ost renderer viewport --intent viewport-usd --profile lookdev
```

Choose the asset with **Open File...** or Ctrl+O after launch. Add `--with`
when its format or material realization needs an imaging bundle. For
separate windows, run the command in separate terminals.

For repeatable animation evaluation, `--time T` sets an initial USD time
code and `--time-step S` advances by S time codes per presented frame.
Without `--time`, stepping starts at the stage's start time. Without playback
or either time option, an animated stage stays at its start, and a static
stage at Default.
This is a fixed sequence, independent of wall time, with no looping;
time codes outside the authored range use USD's sampling behavior. Both
options require `--usd`; opening a replacement restarts its sequence.
An unchanged selected time skips Hydra sync after initialization.
For example, this committed fixture moves a joint and returns to its
initial pose in nine frames:

```sh
ost renderer viewport --intent viewport-usd --profile lookdev -- \
    --usd adapters/viewport/tests/outline-motion.usda \
    --time 1 --time-step 0.25 --hidden --frames 9 --vsync off --overlay off
```

For interactive playback, open a stage with a finite authored start/end range
and use the overlay's `Animation` panel. `Play` / `Pause` and Space toggle
playback. `Time code` seeks within the range; `Start`, `< Step` and `Step >`
seek to the beginning or by one time code. Manual seeks pause. `Speed`
multiplies the stage's time-code rate by 0.05–4; `Loop` wraps at the end,
while disabling it stops on the endpoint. Playing again from that endpoint
restarts at the beginning. Playback defaults to paused, speed 1 and looping.
A successful file open resets the transport with the new stage's range and
the launch settings; cancellation or a failed open preserves it.

`--play` starts wall-clock playback, `--playback-speed N` chooses its multiplier
and `--loop on|off` chooses its endpoint behavior. `--play` requires `--usd`
and an authored animation range. It cannot be combined with `--time-step`;
that option keeps its deterministic per-presented-frame evaluation and
disables interactive transport controls. File-dialog and minimized-window
waits do not advance the wall clock. Paused frames still process pending USD
changes; camera-only frames need no Hydra sync. `Hydra syncs` in the panel and
the final `Animation:` log show this boundary.

The measured regression runs paused, deterministic and wall-clock morph
captures, checking sync counts, static uploads and paused image equality:

```sh
ctest --test-dir build/cy2026-windows-x86_64-py313-lookdev--viewport-usd \
    --output-on-failure -R 'toon-playback|toon-viewport-playback'
```

[Renderer report 37](../reports/renderer/37-2026-10-05-viewport-playback.md)
records this run. Wall-clock playback evaluates the USD scene before
extraction; it does not latch a motion sample at GPU submission.

A build configured with `TOON_AVATAR_RUNTIME_PROVIDERS`, as
[renderer report 47](../reports/renderer/47-2026-10-11-avatar-real-providers.md)
configures it, and `TOON_ENABLE_VIEWPORT` also builds `toon-viewport-avatar`.
With the providers' DLLs on `PATH` and `vrmSchema` and `vrmImaging`
registered, `--avatar-runtime` drives the stage's VRM avatar with
`usd-avatar-runtime`'s expression and LookAt providers from generated input:

```sh
toon-viewport-avatar --usd <avatar> --avatar-runtime --avatar-rate 120
```

`--avatar-rate 0` publishes one result per frame after extraction, for
repeatable runs; `--avatar-lookat <prim>` picks the LookAt and
`--avatar-reset-every N` resets the runtime instance.
`--avatar-motion <stage>` poses the avatar with the runtime's motion clip
provider from the stage's one skeleton; with `usdVrmaFileFormat` registered,
that can be a `.vrma` clip. The `Avatar runtime`
panel and the final `Avatar runtime:` lines show what was published, applied
late and bound
([renderer report 49](../reports/renderer/49-2026-10-11-viewport-avatar-runtime.md)).

For a background-independent foreground preview, expand `Background` in the
viewport overlay and select a solid colour or checkerboard. Both colours
are linear sRGB; the controls affect only composition. For a bounded
checkerboard capture (run from the repository root with the lookdev runtime's
`bin` and `lib` on `PATH`):

```sh
build/cy2026-windows-x86_64-py313-lookdev--viewport-usd/adapters/viewport/toon-viewport --hidden --frames 4 --vsync off --background checkerboard --background-color 0.2 0.25 0.3 --width 640 --height 360 --screenshot build/viewport-composite-cli.ppm
```

The PPM includes the selected background and omits UI. A backend consumer can
request the independent linear premultiplied product through
`PresentSession::RequestForegroundCapture` / `TakeForegroundCapture`; this is
explicit CPU readback. Multisample foreground requires Vulkan `alphaToOne`;
use `--samples 1` if session creation reports that feature missing.
[Renderer report 80](../reports/renderer/80-2026-10-18-viewport-compositing.md)
records the controlled source-over and foreground-isolation checks.

For a VRM stage with the material and file plugins registered, use the same
time options with `--samples 1`, `4` or `8` and `--outlines on` or `off`.
[Renderer report 24](../reports/renderer/24-2026-09-30-outline-stability-cost.md)
records that comparison. Increasing MSAA reduces sampled silhouette
variation; it does not provide temporal filtering.

The AA evaluation driver requires Python with Pillow and a built Hydra
viewport, with the VRM imaging plugin paths and DLL directories registered
as for the runs above:

```sh
python scripts/evaluate_antialiasing.py \
    --viewport <viewport-usd build>/adapters/viewport/toon-viewport \
    --avatar <local Alicia motion stage> --output build/aa-quality
```

Omitting `--avatar` runs only the generated thin-feature fixture. All runs
write local captures, comparison sheets, logs and `summary.json` under the
output directory. The driver requires actual 1x/2x/4x/8x support and MToon
imaging; it fails on a sample-count downgrade. The default avatar sequence
is 1,200 frames from time code 0 by steps of 0.25; `--frames` must exceed
1,024 for the repeated benchmarks to exclude warm-up. The default close-up
pan `(0, 155)`, dolly `12`, times `0`, `29.75`, `299.75` and expected 20
draws fit the tested Alicia motion stage; use `--close-pan X Y`,
`--close-dolly N` and `--avatar-draws N` for another avatar, and ensure its
authored time range covers the chosen sequence. The generated fixture
contains original geometry and textures. Model and avatar captures stay
local. [Renderer report 27](../reports/renderer/27-2026-10-01-antialiasing-quality.md)
records the 4x baseline decision and the limits of its spatial and temporal
measurements.

The outline temporal evaluation additionally requires NumPy. With the same
viewport and plugin environment, run:

```sh
python scripts/evaluate_outline_temporal.py \
    --viewport <viewport-usd build>/adapters/viewport/toon-viewport \
    --avatar <local Alicia motion stage> --output build/outline-temporal
```

Omit `--avatar` for only the generated GPU-skinned thin hulls. Translation
and rotation at two distances are evaluated at 1x/4x/8x against 4x MSAA
at four times the linear resolution. Repeated and returning poses must
match exactly. The optional avatar uses five time codes, 29 through 30
by 0.25, at 1280x720 with a 2560x1440 comparison, and isolates its signed
outline contribution using outlines-on/off pairs. `--avatar-time`,
`--avatar-step`, `--avatar-phases`, `--avatar-draws`, `--close-pan X Y` and
`--close-dolly N` adapt the sequence and view to another asset. Captures,
logs, contact sheets, hashes, commands and `summary.json` remain local.
These are finite sampling comparisons; [renderer report 31](../reports/renderer/31-2026-10-04-outline-temporal.md)
defines the statistics and records remaining temporal limitations.

Opening a raw `.vrm` also needs `usdVrmFileFormat` and
`usdVrmPackageResolver` for embedded textures; `vrmImaging` alone handles
material imaging, not file ingestion. With those local bundles already built
against the same OpenUSD runtime, start on the bootstrap scene and use
`Open File...`:

```sh
ost renderer viewport --intent hydra --profile lookdev \
    --with ../usd-vrm-plugins/plugins/usdVrmFileFormat \
    --with ../usd-vrm-plugins/plugins/usdVrmPackageResolver \
    --with sha256:894fd616f1414d5b393ff0d50abbf7ef18cb603562133c72e642493b48f71667
```

This local-bundle composition opened the requested raw VRM in
[renderer report 23](../reports/renderer/23-2026-09-30-viewport-file-open.md).
Packaged bundles must match the session's target; a `usd` package is not a
`lookdev` package.

`ost test` does not take the workflow tree, so the viewport's Hydra CTest,
`toon-viewport-present-usd`, runs in the `viewport-usd` intent, which builds
the same two adapters:

```sh
ost build --profile lookdev --intent viewport-usd --jobs auto
ost test --profile lookdev --intent viewport-usd
```

In that tree, `ost renderer viewport --intent viewport-usd` picks the
viewport among every executable of that name, and the `usdview` host test
installs a copy under `adapters/hydra2/usdview-install/`, which it may
launch instead; after a change, run `ost test` there before looking.

## Foreground PNG export

For a reusable foreground PNG from the final frame of a bounded viewport run:

```sh
toon-viewport --hidden --frames 4 --vsync off --samples 4 \
    --foreground-output foreground.png
```

Add `--usd <stage>` in a Hydra-enabled viewport to export that stage instead.
The PNG contains straight-alpha sRGB RGBA8 with an sRGB chunk. Conversion
unpremultiplies in linear space before encoding RGB, preserves alpha and
zeros RGB where alpha is zero. Preview backgrounds and UI are excluded.
`--screenshot presented.ppm` may be requested in the same run for the opaque
presented image; this reads back two independent products. Without either
capture request, ordinary frames stay on the GPU. `--foreground-output`
requires `--frames N`; PNG sequences and interactive foreground export are
not provided.

The bounded original RGBA fixture check runs without OpenUSD or a window:

```sh
ctest --test-dir build/plain-cmake -R toon-rgba-fixtures-gpu --output-on-failure
```

It needs Vulkan, compiled shaders and Python 3. The test writes linear RGBA,
production straight-sRGB PNGs, four-background PPM composites, a capture log
and `summary.json` under `<build>/validation/rgba-fixtures/`. A missing GPU is
an explicit skip. The fixtures, independent controls and accepted limits are
[renderer report 83](../reports/renderer/83-2026-10-19-v050-acceptance.md).

## Local VRM reproduction comparison

With the `viewport-usd` build, Pillow/NumPy and the runtime/VRM plugin
environment registered, install the reference packages under ignored build
output and start the local comparison page:

```sh
npm install --prefix build/vrm-reproduction/reference --ignore-scripts \
    --no-audit --no-fund three@0.180.0 @pixiv/three-vrm@3.5.5
python scripts/evaluate_vrm_reproduction.py \
    --viewport <viewport-usd build>/adapters/viewport/toon-viewport \
    --avatar <local VRM 0.x> --avatar <local VRM 1.0> \
    --reference-root build/vrm-reproduction/reference/node_modules
```

Open the printed loopback URL and press `Capture reference set`. It loads
local model bytes through three-vrm with the exported viewport camera;
captures and metadata are saved locally. `--reuse` serves existing viewport
captures after checking the asset hashes/order. The reference evaluates the
raw rest pose and normalizes Lambert light intensity, not animated springs,
constraints or expressions. Models, captures and npm modules are not committed.

For the matching host capture, use the current installed `hdToon`, the same
runtime and VRM plugin paths, and the host Python interpreter. Set
`USDSKELIMAGING_ENABLE_NORMAL_COMPUTATIONS=1`, then for each generated case:

```sh
# Export these environment variables using your shell's syntax.
TOON_COMPARISON_CAMERA=<output>/avatar-0-full-camera.json
TOON_HYDRA_IMAGE=<output>/avatar-0-full-usdview.png
TOON_HYDRA_EVIDENCE=<output>/avatar-0-full-usdview-evidence.log
TOON_EXPECT_MTOON=<expected material count>
TOON_EXPECT_DRAWS=<expected mesh count>
python <runtime>/bin/testusdview <same local avatar> --renderer Toon \
    --testScript scripts/vrm_reproduction_usdview.py
```

This driver fixes the physical framebuffer and session camera and suppresses
host decorations. An interactive renderer session can instead be composed
by `ost renderer view <stage> --profile lookdev --with <VRM plugin>`, adding
the same file-format, resolver and imaging plugins listed above. The OST
renderer command supplies `hdToon`; `ost plugin view` is the plugin-focused
alternative, not a prerequisite for a composed renderer session.

Once all reference and usdview images exist, run
`python scripts/evaluate_vrm_reproduction.py --summarize`. It writes
`summary.json` and a comparison sheet, reporting foreground encoded-sRGB
differences without a universal fidelity threshold.

Continuous outline evaluation captures each presented frame, rather than
starting a new process for every pose:

```sh
python scripts/evaluate_outline_sequence.py \
    --viewport <viewport-usd build>/adapters/viewport/toon-viewport \
    --avatar <local motion stage 1> --avatar <local motion stage 2>
```

Defaults are 61 frames, USD time codes 29 through 89, 20 MToon draws, 4x
MSAA, full/close views at 640×720. Use `--time`, `--step`, `--frames` and
`--draws` for another stage. Preview GIF duration assumes 30 time codes per
second; evidence is indexed by USD time code. Each outlines-on frame must
match an independent repeat, and geometry must upload only once.
`--capture-sequence DIR` and `--camera-output FILE` require bounded
`--frames N`; a sequence and `--screenshot` are mutually exclusive. Captures
omit the overlay and perturb timing, so use separate uncaptured performance
runs. [Report 32](../reports/renderer/32-2026-10-04-vrm-reproduction.md)
records the accepted v0.2.0 baseline and its limitations.

## GPU handoff

A host that lends its Vulkan device includes `<toon/vulkan_handoff.hpp>`,
creates the device from `VulkanHandoffRequirements()`, and passes it, with
the features it enabled, to `CreateOffscreenRenderer(LentVulkanDevice, …)`,
or to `CreateHandoffRenderer` to receive frames on the GPU through
`RenderHandoff`, `Acquire` and `Release`
([GPU handoff policy](../design/GPU_HANDOFF_POLICY.md)). The lending host's
check, with its reference consumer, runs in any Vulkan build:

```sh
ctest --test-dir build/plain-cmake -R toon-handoff-gpu --output-on-failure
```

It turns on validation and synchronization validation on its own instance
when the Khronos layer is installed. The measurements of policy §8, the
readback path and the handoff on the same renderer, are
`toon-handoff-measure`, built with the Hydra adapter; on the policy's
extents and sample counts:

```sh
toon-handoff-measure --shaders <build>/backend/vulkan/shaders \
  --stage <stage.usd> --output readback.json --frames 120 --warmup 60
```

`--extent WxH` and `--samples N`, each repeatable, replace the defaults. A
stage needing format or imaging plugins runs in an environment that
registers them, as `usdview` would. Keep the warmup long enough for the GPU
clocks to settle; renderer reports [97](../reports/renderer/97-2026-10-25-handoff-stage-1.md)
and [98](../reports/renderer/98-2026-10-25-handoff-stage-2.md) record the
baseline and the handoff beside it.

The Kumihimo host of policy §9, `toon-kumihimo-host`, is built by its own
intent, which fetches Kumihimo v0.11.0 at the pinned release commit:

```sh
ost build --profile lookdev --intent kumihimo-usd --jobs auto
ost test --profile lookdev --intent kumihimo-usd
```

An existing `tessera-usd` build directory is not reused: the intent, its
option `TOON_ENABLE_KUMIHIMO` and Kumihimo's own `KUMIHIMO_` options are new
names, so configure afresh.

Text needs nothing installed. Kumihimo's builtin shaper shapes attribute names
in Inter and values in JetBrains Mono. Both fonts are compiled into the host,
and their SIL OFL 1.1 texts are copied to `kumihimo-fonts/` beside it. The
title, section headings, buttons and help text keep Kumihimo's placeholder
face; longer notes use Inter, which wraps between words. Kumihimo's tools
are built too, so `kumihimo_view` checks the views
before the panel builds, and a mistake in a view fails the build at its line
and column.

The host opens a dedicated scene pane beside a resizable, scrollable
Inspector, following `toon-viewport`'s Telemetry window. Its UI is written in
`.kumihimo` views (`adapters/kumihimo/views/`), embedded at build time and
mounted in Kumihimo's `authoring::Runtime`:

- `workspace.kumihimo`: a SplitPane, the Inspector with its collapsing
  sections and scrollbar, and the scene pane, an `ExternalTextureView` whose
  overlay is the camera toolbar. The host binds each frame's scene image to
  its `scene` slot.
- `theme.kumihimo`: the named styles, over Kumihimo's widget looks. The host
  gives Kumihimo's dark palette as the theme.

The Inspector shows the scene, device, target and frame summary, an
**Open File…** button (also Ctrl+O, the Windows file dialog), then these
sections:

- **Rendering** (open at start): MSAA x1/x2/x4/x8, outlines, shadows, MMD
  self-shadow and MMD morph tints.
- **Background**: the colour behind the scene, or a checkerboard with an
  alternate colour and a cell size in physical pixels.
- **Shadow views** (open at start): the shadow statistics, resolution, depth
  and normal bias, filter radius, Reset, and a picture of each view's depth,
  black nearest its light. The pictures need the GPU handoff path; closing
  the section stops the renderer drawing them.
- **Lighting and material**: scene lights, the key-light direction (X, Y, Z),
  direct and ambient strength, the material view, and Reset.
- **Animation** (open at start): Play/Pause, Start, Step -1 and Step +1, the
  time code, speed and loop, and the Hydra sync count. A stage without an
  authored time range shows a note instead. The stage opens paused at its
  first time code.
- **Morphs**: a table of the meshes with resident morph weights. Choose a
  mesh, then one of its weights, to set that weight (an override that needs no Hydra sync) and release one mesh's or
  every override.
- **Materials**: a table of the resident materials. A chosen MToon material's colours and
  factors are edited, each a typed field committed with Enter, as are the
  offset, rotation and scale of the texture chosen in its texture table. Other
  models' values are listed, with their textures and MMD's tints.
- **Skeleton**: draw the bones and joints over the scene, with joint labels.
  Choose a skeleton to list its joints, and a joint to highlight it in the
  scene.
  Skeletons are read only while the section is open or the bones are drawn.
- **Frame**: the frame-interval plot and frame timing.
- **Timing**: the CPU, GPU and Latency tables of `toon-viewport` (mean, p95,
  max and standard deviation over the last 1024 frames, refreshed every
  0.25 s) for the host's stages. The GPU table divides the scene frame as the
  native one does; its slot wait is for this window to finish reading the
  image drawn into, and its work row leaves that wait out.
- **Draws** (mesh parts and materials by shading model, draw calls by part of
  the scene pass and triangles, among others), **Uploads** (last frame and
  session per kind) and **Session** counters.

The settings apply to the next frame's `DrawList`. A different MSAA count
recreates the scene renderer at that count. A new time code syncs Hydra once
and extracts a new draw list. A seek or a step pauses playback, as in
`toon-viewport`. The Time code slider shows the exact time between its
whole-code stops, for ranges of up to 1000000 codes. Speed runs from 0.05x
to 4x. Morph and material edits override the scene until released, as in
`toon-viewport`. A stage that fails to open keeps the current one and shows
why under the button. The renderer produces the scene
pane's physical extent and aspect ratio, not the whole window:

```sh
toon-kumihimo-host --shaders <build>/backend/vulkan/shaders \
  --kumihimo-shaders <build>/adapters/kumihimo/kumihimo-shaders --stage <stage.usd> \
  [--samples N] [--views <dir>]
```

`--samples` sets the initial MSAA count. `--views` loads the `.kumihimo` files
from a folder instead of the embedded copies, so you can edit the layout
without rebuilding.

| Input | Operation |
| --- | --- |
| Inspector's Switch path, or Space | Toggle GPU handoff / CPU readback |
| Open File…, or Ctrl+O | Open another stage |
| Section headers | Expand / collapse a section |
| Radio options, checkboxes, sliders, colour picker, X/Y/Z fields, dropdown, Reset buttons | Change or reset the next frame's render settings |
| Animation buttons, Time code and Speed sliders, Loop | Drive playback |
| Rows of the mesh, weight, material, texture, skeleton and joint tables: press, or arrows, Home / End and Enter | Choose the entry the section edits, lists or highlights |
| Typing in a focused number field, Enter | Edit a value and commit it |
| Reset toolbar button, or R | Reset the camera to the framed scene |
| F | Frame the scene's current bounds |
| O | Hide / show the UI and the bones; the scene fills the window while hidden |
| P | Capture the scene over its background, without the UI, to `toon-kumihimo-N.ppm` in the working directory |
| 1 / 2 / 4 / 8 | Set the MSAA count |
| Toolbar + / - | Dolly in / out |
| Right drag / middle drag in the scene | Orbit / pan |
| Wheel in the scene / Inspector | Dolly / scroll; UI input does not move the camera |
| Drag the Inspector scrollbar's thumb | Scroll the Inspector |
| Drag the divider | Resize the Inspector |
| Tab / Shift+Tab, Enter | Focus controls / activate the focused control |
| Arrows, Home / End with divider focused | Adjust the split / reach its limits |
| Arrows, Home / End with a slider focused | Step the slider / reach its limits |
| Up / Down, Home / End with the scrollbar focused | Scroll the Inspector by a step / to its ends |
| Escape | Cancel a divider or scrollbar drag; otherwise close the window |

Focus is visibly indicated and keyboard traversal reveals clipped Inspector
controls. The scrollbar's thumb takes keyboard focus only while the Inspector
overflows. A button press carries over each new UI snapshot by its author ID,
so telemetry labels keep updating while it is held. Viewport resize and native
capture/focus loss cancel pending presses. Stationary hover is retargeted
after UI replacement. Wheel input, focus reveal and the scrollbar move one
Inspector offset; the scrollbar does not page on track clicks.

This remains an opt-in, non-installed GPU handoff host, not a replacement for
`toon-viewport` or its ImGui controls. Live [VRM](#live-vrm-avatars-in-the-kumihimo-host) and
[MMD](#live-mmd-avatars-in-the-kumihimo-host) avatars have hosts of their own.
Report 129 lists [what is not ported](../reports/renderer/129-2026-12-26-kumihimo-v0110.md#what-is-not-ported)
and what each item needs; [report 130](../reports/renderer/130-2026-12-26-kumihimo-small-ports.md)
ports the first group,
[report 131](../reports/renderer/131-2026-12-26-offscreen-pass-statistics.md)
the statistics by pass,
[report 132](../reports/renderer/132-2026-12-26-kumihimo-checkerboard-keys.md)
the checkerboard and the keys, and
[report 134](../reports/renderer/134-2026-12-26-kumihimo-shadow-views.md)
the shadow view pictures. The letter and digit keys are ignored with
Ctrl held and while a text field has the focus. Morphs and Materials edit one chosen entry at a time. Each frame's Inspector update grows with the sections open (about 0.5 ms
all closed, 1.6 ms all open; report 129). Space switches the path here rather than
playing. Scene editing and localization are not part of this UI slice.

`--smoke <dir>` instead runs a scripted check under validation, comparing
the presented scene region outside the toolbar with the CPU composite of its
product through camera controls, divider dragging, window resize, both
paths, an MSAA change that recreates the renderer, a step to the next
time code that syncs Hydra once, a morph override without a sync, the
skeleton overlay drawn and then hidden, Open File of the same stage and
of a missing one, the checkerboard, the UI hidden with a capture on each
path, and the shadow view pictures. It also checks the Materials list and the Timing tables,
and native
keyboard activation, a scrollbar thumb drag, UI/camera input isolation and
capture cancellation. CTest registers 1x and 4x MSAA smokes plus the
window-free `toon-kumihimo-panel` layout/input/comparison contract.

`--measure <file> [--frames N] [--warmup N]` writes both paths' timings as JSON,
presenting without vsync. Its `width`/`height` remain the window extent;
`render_width`/`render_height` identify the scene product extent. Readback byte
counts include both color and depth on the CPU path. `--width`, `--height` and
`--samples` set the window and MSAA. `--sections closed|default|open` starts
with every section closed, the usual ones open, or every section open, and
the JSON adds the Inspector's update time and Kumihimo's per-stage profile.
Outside `--smoke`, the Inspector's measurements refresh ten times a second, and
at once on input ([report 137](../reports/renderer/137-2026-12-26-kumihimo-inspector-cost.md)).
[Report 129](../reports/renderer/129-2026-12-26-kumihimo-v0110.md) records the
current pin, the selectable tables and the scene overlay;
[report 128](../reports/renderer/128-2026-12-25-kumihimo-v0100.md) Open File, Morphs, Materials, Skeleton and Timing and their
checks; [report 127](../reports/renderer/127-2026-12-22-kumihimo-v090.md) the
scene binding, the palette and the Animation section;
[report 126](../reports/renderer/126-2026-12-13-kumihimo-v080.md) the fonts and
the other sections.

### Live VRM avatars in the Kumihimo host

`toon-kumihimo-vrm` is the same host with a live VRM session (policy §14). Pull
the pinned session package once, then build the intent on the `usd` runtime;
CMake finds the package under `build/avatar-session` (`TOON_AVATAR_SESSION_ROOT`):

```powershell
python scripts/pull_avatar_session.py vrm --target cy2026-windows-x86_64-py313-usd --out build/avatar-session
ost build --profile usd --intent kumihimo-vrm --jobs auto
```

Register the VRM plugins and set PATH as for
[`toon-viewport-vrm`](#live-vrm-motion-and-springs-in-the-dedicated-viewport),
then add the motion to the host's arguments:

```text
toon-kumihimo-vrm --shaders ... --kumihimo-shaders ... --stage <avatar.vrm> --avatar-motion <clip.vrma> [--play]
```

`--loop on|off`, `--secondary-motion on|off` and `--vrm-face` mean what they do
there. Without `--avatar-motion` it is the ordinary host. The **Live avatar**
section has Play / Pause, Reset and Stop; Space still switches the
presentation path. While a session exists, the stage's own transport is not
shown, and morph and material overrides are refused. A stage opened later
plays the same clip; one the runtime refuses leaves the shown avatar playing.

The live smokes, `toon-kumihimo-vrm-smoke-4x` and `-1x`, are registered when
`TOON_VRM_RUNTIME_TEST_STAGE`, `TOON_VRM_RUNTIME_TEST_MOTION` and
`TOON_VRM_RUNTIME_PLUGINS` name local inputs.
[Report 135](../reports/renderer/135-2026-12-26-kumihimo-vrm.md) records them,
the comparison with the native host and the cost.

### Live MMD avatars in the Kumihimo host

`toon-kumihimo-mmd` plays a live MMD session with physics. Besides its package
it needs a Jolt SDK built with set options, which a script makes once; it needs
git, CMake and a C++ compiler. CMake finds both under `build/`
(`TOON_AVATAR_SESSION_ROOT`, `TOON_JOLT_SDK_ROOT`):

```powershell
python scripts/pull_avatar_session.py mmd --target cy2026-windows-x86_64-py313-usd --out build/avatar-session
python scripts/build_jolt_sdk.py --out build/jolt-sdk
ost build --profile usd --intent kumihimo-mmd --jobs auto
```

Register the MMD plugins and set PATH as for
[`toon-viewport-mmd`](#live-mmd-physics-in-the-dedicated-viewport):

```text
toon-kumihimo-mmd --shaders ... --kumihimo-shaders ... --stage <model.pmx> --avatar-motion <motion.vmd> [--play]
```

For a composed stage, add `--avatar-model <original.pmx>`; it applies to that
stage only, not to one opened later. The controls are those of the VRM host.
The motion holds its last key; it does not loop. The **MMD physics admission**
section lists the damping the physics normalized and the joints it left inert.

The live smokes, `toon-kumihimo-mmd-smoke-4x` and `-1x`, are registered when
`TOON_MMD_RUNTIME_TEST_PMX`, `TOON_MMD_RUNTIME_TEST_VMD` and
`TOON_MMD_RUNTIME_PLUGINS` name local inputs.
[Report 136](../reports/renderer/136-2026-12-26-kumihimo-mmd.md) records them.

## Late evaluated input and latency

A host registers `LateFrameSource` through `OffscreenRenderer::SetLateFrameSource`
or `PresentSession::SetLateFrameSource`. Its external rig/expression evaluator
consumes the source owner's motion semantics and publishes renderer values.
The callback reads those already evaluated values after GPU/acquire waits
and structural preparation, before fast writes and recording. It must not
perform USD authoring or scene sync there.

Start each candidate from the same scene snapshot used for ordinary
extraction. Keep its mesh/material order, bindings, static array identities,
slow revisions, joint count and subshape count; update only evaluated fast
values and their normal per-resource revisions. New topology, targets,
textures or material structure go through ordinary scene processing and
extraction. Replace stored candidates when replacing the scene.

For example, a host can store a complete evaluated snapshot under a mutex:

```cpp
struct LatestEvaluatedFrame {
  std::mutex mutex;
  std::optional<Toon::FrameSnapshot> frame;
} latest;

session->SetLateFrameSource({
    [](void* context, Toon::FrameSnapshot& out, std::string&) {
      auto& input = *static_cast<LatestEvaluatedFrame*>(context);
      std::lock_guard lock(input.mutex);
      if (!input.frame) return false;
      out = *input.frame;
      return true;
    }, &latest});
```

The publisher takes the same mutex when replacing `frame`. Keep `latest`
alive until unregistering with `SetLateFrameSource({})`, and keep evaluation
outside the lock. Return the current snapshot even when unchanged: false
with an empty error selects that frame's ordinary extracted input, not a
previously accepted late sample. False with an error fails the frame.
Structural or non-finite candidates fall back atomically; inspect
`late_samples_rejected` and `late_rejection` in the session statistics.

Set `snapshot.inputs.pose`, `.expression`, `.look_at` and `.camera` to the
appropriate input-update times in `Toon::SteadyNanoseconds()` units. Map a
producer clock explicitly; leave absent timestamps zero. The built-in USD
host records time-selection input, not sensor-production time. Its late
commit and current orbit camera require no additional Hydra sync.

Export an uncaptured timing run with:

```sh
toon-viewport --usd <animated stage> --hidden --frames 1200 \
  --time 0 --time-step 0.1 --vsync off --overlay off \
  --telemetry-output <timing.json>
```

The live Latency panel and JSON expose input-to-buffer/submit/present-API
response times and CPU joint/morph/material write costs. Summaries cover
1024 samples with p95/p99, population variance and standard deviation. Each
input update contributes its first completed frame once; missing input
series have count zero. Per-frame JSON timestamps remain available for age
analysis. `present_endpoint` is `vkQueuePresentKHR_return` and
`display_time_measured` is false: use external display instrumentation for
scanout latency. [Report 39](../reports/renderer/39-2026-10-05-late-frame-input.md)
records the receiver regression and representative avatar measurements.

The shared shadow views' cost has two bounded, original fixtures,
`adapters/viewport/tests/shadow-cost.usda` (one distant light) and
`shadow-cost-4.usda` (four): sixteen skinned casters before a backdrop,
moved by pose and weight alone. In the `viewport-usd` tree,
`ctest -R toon-viewport-shadow-cost` draws each 64 frames at 256x256 with
vsync off, fails if a pose or weight uploads a static resource, and writes
`adapters/viewport/tests/shadow-cost*.json` with the device, samples, the
views' resolution and memory, and mean, p95 and p99 of the GPU shadow pass,
GPU work, CPU fit and CPU submit. In the `webgpu-usd` tree
`ctest -R toon-viewport-webgpu-shadow-cost` runs the same fixtures on WebGPU
and writes `shadow-cost*-webgpu.json`; each record names its `backend`. Run
the same stages with `--telemetry-output` for larger measurements;
[report 87](../reports/renderer/87-2026-10-21-shared-shadow-acceptance.md)
records them, and [report 94](../reports/renderer/94-2026-10-25-webgpu-acceptance.md)
both backends side by side.

In a USD viewport session, expand `Materials` to inspect effective normalized
values, renderer material ids and the meshes bound to them. Expand a material
to see its model, alpha mode, sidedness and override activity. For MToon,
drag colour/scalar or texture-transform fields, or Ctrl+click to enter a
numeric value. Colours are linear. `Release material override` and
`Release all material overrides` resume the latest evaluated scene values.
These controls use the same late commit as the Morphs panel, so edits require
no USD authoring or Hydra sync. Model, alpha mode, sidedness and texture ids
are display-only. PreviewSurface values remain read-only in the panel; readable networks
draw through the basic PBR realization. Runtime expression names and source-owner mappings
are not supplied by these renderer-id diagnostics.

### PreviewSurface reference comparison

With the lookdev runtime's `bin` and `lib` on `PATH`, `lib/python` on
`PYTHONPATH` and the current `hdToon` resources registered in
`PXR_PLUGINPATH_NAME`, run with the matching Python, Pillow and NumPy:

```sh
python scripts/evaluate_preview_surface.py --testusdview <lookdev>/bin/testusdview
```

The driver captures the same controlled USD fixture through Storm and
hdToon, writes generated textures, PNGs, logs, hashes, `summary.json` and
`comparison.png` under `build/preview-reference/` (or `--output`). It needs
a desktop OpenGL context and Vulkan device. Its exit code checks matching
cases, sensitivity to input changes, independent channel/opacity controls
and two bounded known differences;
`reference_equivalent` remains false for the full set. The cases, measured
errors and limitations are recorded in renderer reports
[75](../reports/renderer/75-2026-10-18-preview-surface-reference.md) and
[76](../reports/renderer/76-2026-10-18-preview-surface-extended-reference.md).
The worker matches usdview's opaque clear to the backend's fixed linear
`(0.05, 0.10, 0.15, 1)` and checks its encoded pixels; it does not establish
transparent output or a background-mode API. Curved and 70-degree grazing
surfaces use their own saved interior measurement masks. The scalar cases
compare texture quadrants to constant-input captures and verify Mask cutoff
and linear Blend over the fixed opaque clear, excluding silhouette/MSAA
edges and texture transitions.


### Live VRM motion and springs in the dedicated viewport

Enable `TOON_ENABLE_HYDRA2`, `TOON_ENABLE_VIEWPORT`, `TOON_ENABLE_AVATAR_STATE`
and `TOON_VRM_RUNTIME_VIEWPORT`, on the `usd` runtime the package is built for.
[`avatar-session-pins.json`](../../adapters/viewport/avatar-session-pins.json) pins
the published `avatarVrmSession` and its owners by digest, and configuration refuses
another version. Pull them and pass the printed prefixes:

```powershell
$prefixes = python scripts/pull_avatar_session.py vrm --target cy2026-windows-x86_64-py313-usd --out build/avatar-session
cmake -S . -B build/vrm-viewport -DTOON_ENABLE_HYDRA2=ON -DTOON_ENABLE_VIEWPORT=ON `
  -DTOON_ENABLE_AVATAR_STATE=ON -DTOON_VRM_RUNTIME_VIEWPORT=ON "-DCMAKE_PREFIX_PATH=$prefixes" `
  "-DTOON_AVATAR_RUNTIME_INCLUDE_DIR=$($prefixes.Split(';')[0])/include"
cmake --build build/vrm-viewport --config Release --target toon-viewport-vrm
```

Register matching contract-v2 VRM schema, imaging, VRM/VRMA file-format and
package-resolver resources, and put their DLLs plus OpenUSD/runtime on PATH:

```text
toon-viewport-vrm --usd <avatar.vrm> --vrm-springs --avatar-motion <clip.vrma> --play
```

The **VRM motion + springs** panel and Space control playback. Reset restarts
the animated pose and spring history and pauses; Stop releases the session,
and Play rebuilds it. Default `--loop on` explicitly resets at wrap;
`--loop off` holds the final clip pose while springs continue. Start another
session with `--secondary-motion off` for motion-only comparison. `--vrm-face`
also selects expressions and LookAt, with a generated wave of weights and a
circling gaze point as this host's input; the avatar must author both, and a
target that does not match a resident one refuses the session. The runtime
owns 60 Hz ticks, up to four catch-up ticks and retained backlog. Late reads
only deliver retained output. USD seek/step/speed options are refused.

For opt-in resident checks, configure `TOON_VRM_RUNTIME_TEST_STAGE`,
`TOON_VRM_RUNTIME_TEST_MOTION` and `TOON_VRM_RUNTIME_PLUGINS` with local inputs
and plugin resource directories. Build `toon-vrm-runtime-test` and run CTest
with `-R '^toon-vrm-runtime-resident$'`. Assets are not copied or committed.
Renderer reports [110](../reports/renderer/110-2026-10-29-live-vrm-springs.md),
[118](../reports/renderer/118-2026-11-01-live-vrm-face.md) and
[119](../reports/renderer/119-2026-11-01-avatar-sessions-from-packages.md) record AliciaSolid
display and the remaining parity/admission limits.

### Live MMD physics in the dedicated viewport

The optional `toon-viewport-mmd` consumes the installed runtime's
[native MMD session](https://github.com/animu-sphere/usd-avatar-runtime/blob/main/docs/architecture/MMD_SESSION.md).
Use the `avatarMmdSession` package on the `usd` runtime: `physicsUsd` compares the OpenUSD
headers it finds with its own and refuses `lookdev`.
[`avatar-session-pins.json`](../../adapters/viewport/avatar-session-pins.json) pins the published package and its
owners by digest, and configuration refuses another version. The package needs a
[deterministic Jolt SDK](https://github.com/animu-sphere/usd-avatar-runtime/blob/main/docs/architecture/MMD_SESSION.md#package-boundary)
as well, which `scripts/build_jolt_sdk.py` builds. The importer and renderer core remain physics-free. The host reads the session's
`DampingNormalizations()` and `InertJoints()` APIs; it does not repair source USD.

Pull the pinned libraries, and add the Jolt SDK to the prefixes:

```powershell
$pulled = python scripts/pull_avatar_session.py mmd --target cy2026-windows-x86_64-py313-usd --out build/avatar-session
$avatar = $pulled.Split(';')[0]
$jolt = python scripts/build_jolt_sdk.py --out build/jolt-sdk
$prefixes = "$pulled;$jolt"
cmake -S . -B build/mmd-viewport -DTOON_ENABLE_HYDRA2=ON -DTOON_ENABLE_VIEWPORT=ON `
  -DTOON_ENABLE_AVATAR_STATE=ON -DTOON_MMD_RUNTIME_VIEWPORT=ON `
  "-DCMAKE_PREFIX_PATH=$prefixes" "-DTOON_AVATAR_RUNTIME_INCLUDE_DIR=$avatar/include"
cmake --build build/mmd-viewport --config Release --target toon-viewport-mmd
```

Register MMD schema, imaging and file-format plugins, with matching OpenUSD,
runtime and owner DLLs on PATH, then launch:

```text
toon-viewport-mmd --usd <model.pmx> --mmd-physics --avatar-motion <motion.vmd> --play
```

For a composed USD/USDZ stage, add `--avatar-model <original.pmx>` so runtime
control reads the original owner data while rendering uses the composed stage.
The host validates the joint/morph/primary-UV/material bindings; source and display data
must correspond. Author stage-wide up-axis, metre/kilogram units and default
prim on the composition's root layer. This option applies no damping repairs
and admits no unsupported morph outputs automatically. Bounded `--frames` runs
return failure when runtime evaluation is refused, rather than counting window
presentation alone as successful animation.

Before comparing `MMD physics timing`, confirm the renderer and every dependency
were compiled optimized: `CMAKE_BUILD_TYPE=Release` adds nothing when
`CMAKE_CXX_FLAGS_RELEASE` is empty, and `build.ninja` then shows no `/O2`
([report 116](../reports/renderer/116-2026-10-31-live-mmd-identity-cost.md)).

Material morph delivery requires the runtime's material-capable session. Its
six canonical inputs and independent sampled tint coefficients map to resident
MMD materials. Add `--mmd-morph-tints on` to request full.fx tint realization;
the default follows MMD's untinted reading. Generate optional two-material
acceptance inputs using the runtime's `tools/generate-mmd-material-fixture.py`,
then set `TOON_MMD_MATERIAL_TEST_PMX` and `TOON_MMD_MATERIAL_TEST_VMD` alongside
the existing MMD test inputs. Run `toon-mmd-material-resident` and
`toon-viewport-mmd-material`; scope and measured evidence are in
[report 111](../reports/renderer/111-2026-10-29-live-mmd-materials.md).

To compare generated canonical material delivery with runtime-published
USD/Hydra, also configure `TOON_MMD_MATERIAL_PROVIDER_TEST=ON`, build
`toon-hydra2-mmd-material-test`, and run CTest with
`-R '^toon-renderer-mmd-material-(cpu|gpu)$'`. The same generated material
inputs and installed plugin directories are required. Sampled tint realization
is OFF; GPU comparison holds geometry at the imported baseline. See
[report 113](../reports/renderer/113-2026-10-31-mmd-material-parity.md).

**MMD live physics** and Space control Play/Pause. Reset pauses and reconstructs
the frame-zero world; Stop closes it and restores authored output; another Play
builds a new session. Closing/replacing the stage releases its old runtime
before its resources. VMD plays once then holds; automatic looping and arbitrary
seek are unavailable. USD `--time`, `--time-step` and speed are rejected.
Source edits require Stop/rebind. The Animation panel samples ordinary USD and
does not control physics.

The Avatar runtime panel's **MMD physics admission** section lists normalized
damping attribute paths with original/effective coefficients and owner-classified
inert joint paths. Records refresh after successful construction/Reset and clear
on Stop. The final run log includes the same records and their counts. Admission
semantics remain owned by the runtime/MMD packages; the renderer displays
their returned values. See [report 112](../reports/renderer/112-2026-10-31-mmd-admission.md).

Runtime owns 120 Hz ticks, bounded catch-up and retained backlog; slow models
can fall behind wall time. The log separates runtime milliseconds per tick,
resident conversion milliseconds per result and GPU timings. Unchanged results
over an unchanged scene reuse conversion at late reads and paused frames.

For opt-in tests, set `TOON_MMD_RUNTIME_TEST_PMX` to the owner's generated
`live-physics-morph.pmx`, `TOON_MMD_RUNTIME_TEST_VMD` to generated
`live-physics-uv-mixed.vmd`, and `TOON_MMD_RUNTIME_PLUGINS` to the three MMD
plugin resource directories. Also build `toon-mmd-runtime-test` and
`toon-mmd-admission-test`, then run CTest with
`-R 'toon-mmd-runtime-(cache|admission)|toon-viewport-mmd-runtime'`. Tests compare
cached/uncached joint/morph/UV/tangent streams and upload revisions through
reset/baseline commits/restart, and check actual viewport playback, stage
replacement, one Hydra sync and teardown. The admission check authors test-only
anonymous-layer declarations, checks original/effective damping and inert paths,
resident replay, Reset refresh, retained status, Stop/restart and unchanged USD.
No third-party model is required.

[Renderer reports 107](../reports/renderer/107-2026-10-27-live-mmd-viewport.md) and
[119](../reports/renderer/119-2026-11-01-avatar-sessions-from-packages.md)
record private-input display and performance limits. Material morphs,
additional UV output, private Hydra/direct parity, multi-avatar lifecycle and
representative L3 acceptance remain open.
