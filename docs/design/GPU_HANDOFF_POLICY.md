---
status: accepted
owner: hydra-toon
---

# GPU handoff policy

> The v0.8.0 host-integration RFC, accepted on 2026-10-25. It realizes the
> logical contract of [RENDER_OUTPUT_POLICY.md §7](RENDER_OUTPUT_POLICY.md#7-gpu-texture-handoff)
> for one integration, an in-process Vulkan image handoff on a device the
> host owns, and wins over it on that integration. What the product contains
> stays with the render output policy (§1–§5 there); frames and
> synchronization follow [DESIGN_POLICY.md §17–§19](DESIGN_POLICY.md#17-vulkan-frame-architecture)
> and its [KPIs](DESIGN_POLICY.md#23-performance-kpis); placement follows
> [PROJECT_LAYOUT.md](../architecture/PROJECT_LAYOUT.md); what the host owns
> follows [INTEGRATION_SCOPE_POLICY.md](INTEGRATION_SCOPE_POLICY.md).
> Implementation status belongs to the
> [capability matrix](../reference/CAPABILITY_MATRIX.md); the milestone's
> acceptance is recorded in the [v0.8.0 release record](../releases/v0.8.0.md).
> Stage 1, the lent device and the readback baseline, is
> [report 97](../reports/renderer/97-2026-10-25-handoff-stage-1.md); stage 2,
> the ring and the reference consumer,
> [report 98](../reports/renderer/98-2026-10-25-handoff-stage-2.md); stage 3,
> the Tessera host, [report 99](../reports/renderer/99-2026-10-25-handoff-stage-3.md);
> and stage 4, the §10 evidence,
> [report 100](../reports/renderer/100-2026-10-25-handoff-acceptance.md).
>
> §13, shadow view previews, was accepted on 2026-12-26 with HOST-Q4 to
> HOST-Q6 (§11), after that milestone. §14, live avatars in the Kumihimo
> host, was accepted on the same day with HOST-Q7 to HOST-Q9.

## 1. Purpose and decisions

The renderer's reusable RGBA product reaches the CPU today wherever it
leaves the renderer: the offscreen renderer reads it back into a
`ColorProduct`, and `hdToon` copies that into its `HdRenderBuffer`. Only the
standalone viewport consumes it on the GPU, inside the renderer. This policy
lets a host application sample the product on the GPU without per-frame CPU
readback, keeping readback as an explicit, measured fallback. Three
decisions were taken by the project on 2026-10-25 and shape the rest:

- **Same-device Vulkan image.** The handoff is in-process: the renderer draws
  on a Vulkan device the host created and lends it, and gives the host the
  product image, its view and a timeline-semaphore value to wait for, with
  every field §7 requires. No external memory, shared handle or second API
  is involved (§2–§6).
- **Tessera is the first consumer.** Tessera, renamed Kumihimo in its
  v0.7.0, has an optional Vulkan module that borrows a host device and samples
  a host `VkImageView` in `SHADER_READ_ONLY_OPTIMAL` ([Kumihimo rendering](https://github.com/animu-sphere/kumihimo/blob/main/docs/architecture/rendering.md#implemented-vulkan-primitive-boundary)).
  A host that draws an avatar and Kumihimo UI in one window is the shape a
  Mimikuri application, one of Kumihimo's intended consumers, would take; its
  own requirements are not yet available. A reference consumer in this repository
  carries the exact acceptance; the Kumihimo host demonstrates it (§9).
- **Vulkan only.** The WebGPU backend keeps CPU readback; a WebGPU handoff,
  cross-process sharing and Hgi interop are later integrations built on the
  same logical contract (§12).

## 2. Device ownership

The host owns the Vulkan instance, physical device, logical device and
queue, and their lifetime. It lends them to the renderer when creating it;
the renderer owns everything it creates on that device — command pool,
pipelines, caches, shadow and product images, its timeline semaphore — and
destroys them before the host may destroy the device.

- **Requirements.** The renderer publishes what it needs before the host
  creates the device: Vulkan 1.3, a graphics queue family, the scene
  features `SupportsSceneFeatures` checks today (timeline semaphores, dynamic
  rendering, Synchronization2, dynamic sampled-image indexing among them),
  `alphaToOne` as optional, and the colour/depth/shadow formats. A host
  device missing one is refused with the missing item named, as an owned
  device is today. Vulkan cannot report which features a created device
  enabled, so the host states them when it lends the device; the renderer
  checks that statement and the physical device's support. The renderer
  enables no extension the host did not.
- **Queue.** The host gives one queue and its family. The renderer submits
  to it only inside its own render call, on the caller's thread; the host
  does not submit to the same queue concurrently, which Vulkan's external
  queue synchronization requires. A host that wants concurrency lends a
  second queue of the same family.
- **Owned devices stay.** `CreateOffscreenRenderer` and the present session
  keep creating their own device; a borrowed device is an additional entry
  point, and the scene code below it is the same.

## 3. Public boundary

Public headers carry no Vulkan types, as
[`PresentSurfaceProvider`](../../include/toon/vulkan_present.hpp) already
does: handles travel encoded in `std::uintptr_t` and enumerations as their
numeric values. The handoff entry point and its descriptor live in a new
public header of the Vulkan backend, `include/toon/vulkan_handoff.hpp`,
added to PROJECT_LAYOUT before code. The core library and the Hydra adapter
do not see it. The boundary check keeps `vulkan.h` out of every public
header.

## 4. Product images

- **Contents.** The handed-off image is the reusable product of
  [render output policy §1–§5](RENDER_OUTPUT_POLICY.md#1-product-and-consumers):
  linear sRGB stored in `R8G8B8A8_UNORM`, linear transfer, premultiplied
  alpha, single-sampled (the resolve target at 4x), origin at the top left.
  It is byte-identical to the `ColorProduct` the same frame reads back. No
  display encoding, unpremultiplication or flip happens on the producer.
- **Ring.** The renderer keeps a small ring of product slots, each an image
  with `COLOR_ATTACHMENT`, `SAMPLED` and `TRANSFER_SRC` usage and one view.
  A frame renders into a slot no consumer holds; the depth used to draw it
  stays internal. The ring has three slots unless the host asks for two to
  four when it creates the renderer (HOST-Q1, §11).
- **Layout.** A handed-off slot is in `SHADER_READ_ONLY_OPTIMAL`, made so by
  the frame's own commands. Consumers sample it in that layout and must not
  transition it. The renderer moves it back to an attachment layout only
  after it is released (§5).
- **Queue family.** Producer and consumers use the same queue family in
  v0.8.0; no queue-family ownership transfer is defined. A host lending
  queues of different families is refused.

## 5. Synchronization and ownership

- **Readiness.** The renderer's existing timeline semaphore carries every
  frame's completion: frame N signals value N. The descriptor names the
  semaphore and N; a consumer waits for N before the stage that samples the
  image. The CPU waits for nothing of frame N (design policy §19); as every
  frame does, the next render call waits for frame N before reusing what it
  wrote, which is the one frame in flight below.
- **Release.** A consumer releases a slot by giving the renderer its own
  timeline semaphore and the value it signals once its last read of that
  slot has executed. The renderer makes its next use of the slot wait for
  that value on the GPU, at the colour output stage where its transition
  is; a value already reached when a render call starts is forgotten, and
  so the consumer's semaphore must stay valid only until then, or until the
  renderer is destroyed, whose teardown waits for values not yet reached.
  Several consumers each release; the slot returns to the ring only when
  every consumer that acquired it has. A consumer that did not read the
  slot releases it without a semaphore.
- **Holding.** A consumer may hold the latest slot across several producer
  frames. When every slot is held, the next render call does not overwrite
  one: it reports that no slot is free and draws nothing, so the host
  decides between waiting and releasing. The renderer never blocks on a
  consumer's CPU.
- **Frames in flight.** One frame in flight stays the low-latency default
  (design policy §18); the ring exists for consumers' reads, not for more
  producer frames.

## 6. Identity, timing and interpretation

Every handoff descriptor carries:

| Field | Value |
| --- | --- |
| Resource | Encoded `VkImage` and `VkImageView`, extent, `VkFormat`, slot index and ring generation |
| Interpretation | Colour space linear sRGB, transfer linear, alpha premultiplied, origin top left |
| Readiness | Encoded timeline `VkSemaphore` and the value N to wait for |
| State | `SHADER_READ_ONLY_OPTIMAL`, the queue family index |
| Identity | Frame number N, the render world's scene revision, the late sample applied, if any |
| Timing | Producer steady-clock nanoseconds at render start and submit, in the clock [DESIGN_POLICY §23](DESIGN_POLICY.md#23-performance-kpis) names; the GPU time, when timestamps exist, is known only once the frame completes, so the renderer's statistics carry it with its frame number after the next render call, divided into the frame's parts (`OffscreenGpuTimes`), where the wait for the slot's consumers is a part of its own |

Consumers needing straight alpha or display encoding convert at their own
boundary ([render output policy §5](RENDER_OUTPUT_POLICY.md#5-hydra-and-viewport-boundaries)).

## 7. Resize, device loss, consumers and capture

- **Resize.** A render call at a new extent starts a new ring generation.
  Slots of the old generation are destroyed only after their release; the
  descriptor's generation tells a consumer its view has changed.
- **Device loss.** A render call that observes `VK_ERROR_DEVICE_LOST`
  reports it as its own status and hands nothing off. The renderer does not
  recover: the host destroys it, recreates its device and a new renderer,
  and re-acquires. Scene resources are rebuilt from the render world.
- **Several consumers.** Any number of consumers on the same device may
  acquire the same slot; each releases independently (§5). Consumers on
  another device or process are outside v0.8.0 (§12).
- **Capture.** The explicit readback stays: a capture request makes the
  next handoff frame copy its slot on its way to consumers, and taking the
  capture waits for that frame and returns a `ColorProduct` byte-identical
  to what consumers sample. Screenshots and the CPU fallback use it;
  ordinary handoff frames read nothing back.

## 8. Readback fallback and measurement

The CPU product path remains supported and is the fallback where a host
cannot lend a device or a backend cannot hand off. Its cost is measured, not
assumed: at 1,920 × 1,080 and 3,840 × 2,160, 1x and 4x, on a canonical scene
and an avatar, both paths report CPU render-call time, GPU frame time, bytes
read back and producer-to-ready latency as p50/p95/p99, beside each other.
The handoff must remove the readback bytes and the CPU wait for completion
and must not raise GPU frame time beyond the measured cost of the ring's
barriers.

The measurement host lends its own device, without the validation layer, so
both paths draw on the same device and the layer's cost is not counted as
the renderer's. The fallback is measured as it should run: its readback
buffers are in host-cached memory, which the CPU reads at memory speed
rather than through uncached system memory.

## 9. Consumers

- **Reference consumer.** A test host in this repository creates the
  device, lends it, acquires each frame's slot, waits, samples it into its
  own target composited source-over onto a background, releases, and reads
  that target back. Its image equals the CPU composite of the readback
  product over the same background exactly, at 1x and 4x, through resize,
  several consumers, held slots and capture, with Vulkan validation and
  synchronization validation clean.
- **Kumihimo host.** A Win32 example host draws an avatar through the
  handoff and Kumihimo UI through `kumihimo::vulkan` into one swapchain image,
  binding the product with `bind_image` as a premultiplied image and
  retiring it with Kumihimo's frames. It is an example in this repository
  behind an opt-in intent with a pinned Kumihimo (HOST-Q2 and HOST-Q3, §11,
  settled when the library was named Tessera).
- **Not consumers here.** `hdToon` in `usdview` keeps CPU readback: the
  canonical `lookdev` runtime ships HgiGL only, so a zero-copy Hydra path is
  Vulkan-to-OpenGL interop, a later integration (§12). The standalone
  viewport keeps compositing inside the renderer.

## 10. Evidence

Acceptance records, in renderer reports, the reference consumer's exact
comparisons over the [RGBA fixtures](RENDER_OUTPUT_POLICY.md#6-evidence-boundary-and-additional-outputs),
the resize/hold/several-consumer/capture/device-loss behaviours (device
loss by a destroyed-and-recreated device, as forcing a real loss is not
reproducible), validation output, the §8 measurements, and the Kumihimo
(then Tessera) host's frames inspected and compared with the reference consumer's.

## 11. Open questions

| ID | Question | Proposal |
| --- | --- | --- |
| HOST-Q1 | Ring depth: two slots (one rendering, one held) or three (a consumer may hold one while another is pending), and whether a host may choose | Settled 2026-10-25: three slots by default, so two consumers holding different slots leave one to render into; a host may ask for two to four when it creates the renderer, two suiting a single consumer that wants the memory back |
| HOST-Q2 | How premultiplied alpha meets Tessera's straight-alpha image pipeline: a per-image premultiplied flag in Tessera, or a conversion pass in the Tessera host | Settled 2026-10-25: Tessera gains a per-image premultiplied option on `bind_image`, blending such an image as premultiplied, through a change in Tessera's repository. The host binds the product as it is, without a conversion pass whose unpremultiplication would lose 8-bit precision at low alpha and bleed at edges, so its frames stay comparable with the reference consumer |
| HOST-Q3 | Where the Tessera host lives: an example in this repository behind an opt-in intent with a pinned Tessera, or an example in Tessera's repository consuming a published `toon` package | Settled 2026-10-25: an example in this repository behind its own opt-in intent, with Tessera pinned to a commit. The handoff API ships first in v0.8.0, so a host consuming a published `toon` package could not be part of this milestone's acceptance |
| HOST-Q4 | Whether shadow previews travel with the product's slot or have a ring and descriptor of their own | Settled 2026-12-26: with the slot (§13), so one wait and one release cover both and they always show the same frame. A ring of their own would let a consumer hold a preview without its product, which no consumer asks for |
| HOST-Q5 | The preview's size, and who chooses it | Settled 2026-12-26: 256 texels on a side of each view, or 128 to 512 as the host asks when it creates the renderer; fixed for the renderer's life, so a slot's image is never replaced while the slot lives |
| HOST-Q6 | Which depth the grey shows | Settled 2026-12-26: the stored depth, as the viewport's preview shows it. A spot light's perspective depth then lies mostly near white; making it linear would be a change to both previews together |
| HOST-Q7 | One Kumihimo host that plays both VRM and MMD, or one for each | Settled 2026-12-26: one for each, `toon-kumihimo-vrm` and `toon-kumihimo-mmd` (§14). The published session packages each carry the `AvatarRuntime` CMake package and core, and refuse to be resolved together, so one host would need a combined package from `usd-avatar-runtime` first |
| HOST-Q8 | How a build finds the session packages | Settled 2026-12-26: from the pins, in the folder `pull_avatar_session.py` fills, so `ost build --profile usd --intent kumihimo-vrm` needs no paths (§14). The alternative is the native hosts' hand-written `CMAKE_PREFIX_PATH` |
| HOST-Q9 | How the user chooses the motion | Settled 2026-12-26: on the command line, as the native hosts do (§14). A file dialog for it can follow, since it changes no contract |

## 12. Outside this policy

A WebGPU handoff; cross-process or cross-API sharing (Vulkan external memory
to Direct3D 11 shared handles, Spout, OpenGL memory objects); Hgi interop and
a zero-copy `hdToon` AOV; queue-family ownership transfer; depth, normal or
identity AOV handoff; consumers on other devices; Linux. Each becomes its own
integration when a consumer asks for it, reusing §4–§7's meanings.

## 13. Shadow view previews

A debug picture of each shared shadow view
([shadow policy §8](SHADOW_POLICY.md#8-fast-path-cost-and-evidence)) for a
host that draws its own UI. The standalone viewport needs no contract for
its preview: its overlay is drawn by the renderer, which samples the shadow
map's layers in the same frame (`kOverlayShadowView`). A host's UI is drawn
by another renderer, after the frame, so it must be given an image.

**Decision, 2026-12-26: hand off a picture, not the shadow map.** The renderer
draws the views into a small colour image, and that image follows the
product's rules (§4, §5). The shadow map itself stays internal:

- It is one image, not a ring. The next frame draws over it, so a consumer
  holding it would block the renderer or read another frame's depth.
- It is a D32 array whose resolution and layers change with the settings
  and the lights ([shadow policy §5](SHADOW_POLICY.md#5-views-and-resources)).
  Handing it off would make that layout public, and a UI renderer that
  samples 2D colour images could not show it without a pass of its own.

### Image

- **Tiles.** One `R8G8B8A8_UNORM` image per slot, of two by two square
  tiles, one for each of the four views a frame can have
  (`kShadowViewCapacity`). View *i* is in column *i* mod 2, row *i* div 2,
  counted from the top left. One image is one binding for the host, which
  shows a tile by its source rectangle.
- **Contents.** Grey is the view's depth, 0 nearest the light and 1 at the
  far side, stored as a linear value with alpha 1, so the product's
  interpretation (§6) holds for it too. Each texel takes the nearest texel
  of the shadow map, unfiltered. The view's up is at the top of its tile;
  the host flips nothing. On an sRGB target it looks as the viewport's
  preview does on one. A tile without a view is transparent black.
- **Not a depth product.** Eight bits of grey are for looking at. Depth
  handoff stays outside this policy (§12).

### Request and lifetime

- **Off by default, switched per frame.** The host turns previews on and
  off between render calls, for example with the section that shows them.
  While off, the renderer records no pass for them. A slot's preview image
  is created the first time a frame draws previews into that slot, and lives
  until the slot is destroyed. A host that never asks allocates nothing.
- **Same slot, same synchronization.** The preview has no semaphore, value,
  acquisition or release of its own. The frame's value covers both images,
  and a consumer's release value must follow its last read of either. Resize,
  held slots, several consumers and device loss follow from §5 and §7.
- **Layout.** `SHADER_READ_ONLY_OPTIMAL` when handed off, as the product;
  consumers never transition it.
- **Pass.** Drawn after the scene pass and before the slot's final
  transition, in the frame's own command buffer. Its image is made an
  attachment in the same barrier as the product, so the wait for the slot's
  consumers stays one wait. Its GPU time is a part of `OffscreenGpuTimes` of
  its own, and the parts still add up to the frame.
- **Device.** It needs no feature, format or extension beyond §2's.

### Descriptor

`HandoffImage` gains:

| Field | Value |
| --- | --- |
| Resource | Encoded preview `VkImage` and `VkImageView`, or 0 when the frame drew none; the texels on a side of a tile |
| Views | How many tiles are drawn and, for each, its light's `LightId` (0 for the fallback key), whether it is perspective and its depth range in scene units, as the core's `ShadowView` has them |

The format, layout, queue family, semaphore, value, slot and generation are
the product's. A frame that draws no shadow view hands off no preview, even
when previews are on.

### Cost

At 256 texels a tile, the image is 512 × 512, 1 MiB of texels a slot and
3 MiB for the default ring. The pass draws at most four small quads. Both the
memory and the GPU time are measured with previews on, and the frame with
previews off must cost what it does today.

### Consumers and fallback

- **Kumihimo host.** Binds each slot's preview beside its product and shows
  each tile through an `ExternalTextureView` in its Shadow views section,
  requesting previews only while the section is open and the UI shown. As
  Kumihimo v0.11.0's `ExternalTexture` takes a source rectangle, no change to
  Kumihimo is expected.
- **Readback path.** `ColorProduct` gains no preview. The host's section says
  that the images need the GPU handoff.
- **Unchanged.** The viewport keeps its overlay preview on both backends.
  `hdToon` and WebGPU's offscreen renderer have none.

### Evidence

- A fixture of planes at known depths, under one and several lights
  (directional and spot): each tile's grey equals the depth the core's
  `ShadowView` projects, within one 8-bit step, with the right side up and the
  right light named.
- The product is byte-identical with previews on and off.
- Previews switched on and off, with held slots, resize, another shadow
  resolution and a changing number of lights, under validation and
  synchronization validation with no messages.
- The Kumihimo host's section inspected beside the viewport's on one avatar.

### Stages

1. The renderer: the pass, the descriptor and the reference consumer's checks.
2. The Kumihimo host's section, its smoke and the measurements.

## 14. Live avatars in the Kumihimo host

Live VRM motion with springs, and live MMD motion with physics, in the
Kumihimo host. The native `toon-viewport-vrm` and `toon-viewport-mmd` have
both ([building guide](../guides/BUILDING.md#live-vrm-motion-and-springs-in-the-dedicated-viewport)).
Evaluation stays with `usd-avatar-runtime`
([integration scope](INTEGRATION_SCOPE_POLICY.md#1-the-rule)): the host
passes it elapsed time, applies its results and shows its status.

### Hosts and packages

| Host | Session package | Also needs | Intent |
| --- | --- | --- | --- |
| `toon-kumihimo-host` | None | Nothing new | `kumihimo-usd`, on `lookdev` as today |
| `toon-kumihimo-vrm` | `avatarVrmSession` 0.3.0 | Nothing else to build | `kumihimo-vrm`, on `usd` |
| `toon-kumihimo-mmd` | `avatarMmdSession` 0.4.0 | A deterministic Jolt 5.5.0 SDK, built locally | `kumihimo-mmd`, on `usd` |

- **Pins.** The versions and digests are those of
  [`avatar-session-pins.json`](../../adapters/viewport/avatar-session-pins.json),
  shared with the native hosts, so the two hosts of a format cannot differ.
- **Runtime.** The packages are built for the `usd` runtime, and the MMD
  owner's refuses `lookdev`.
- **Finding packages.** `scripts/pull_avatar_session.py` already places each
  library under its digest. CMake derives those folders from the pins, under
  one root (`build/avatar-session` by default), and stops with the command to
  run when one is missing. It downloads nothing itself.
- **Jolt.** A script builds the SDK from a pinned commit with the settings
  the physics package checks. It is needed by the MMD host only.
- **Not ported.** `toon-viewport-avatar`, the provider test host. The VRM
  session's generated face input covers expressions and LookAt.
- **Boundary.** All three are opt-in and never installed. The core, the
  backends and the published package gain no dependency.

### Host behaviour

- **Shared code.** The session code of the native hosts (`vrm_runtime.cpp`,
  `mmd_runtime.cpp`) is compiled as it is, behind `AvatarRuntime`. Only the
  frame loop and the panel are this host's.
- **Frame.** Tick once with the elapsed time, update the scene, apply the
  result, extract, then apply the newest result again in the late read. The
  late read never evaluates. Both presentation paths take it.
- **Controls.** Play, Pause, Reset and Stop, with the state, tick, time,
  backlog and error, then a section with the runtime's identity, counts,
  mismatches and diagnostics. Space keeps switching the presentation path.
- **While live.** The USD transport is not shown, and morph and material
  overrides are refused with a message, as in the native hosts.
- **Opening a file.** The new scene's session is started before the shown one
  is replaced, so a stage the runtime refuses leaves the old one playing.

### Evidence

- The panel's section in the window-free panel test, with no session.
- The existing smoke, unchanged, in each of the three builds.
- A live smoke under validation, registered only when local inputs are
  configured, as for the native hosts: zero refusals and mismatches, one
  Hydra sync, and presented frames equal to the CPU composite.
- One VRM and one MMD avatar beside the native host, with the cost of a frame.
- Avatars, motions and captures stay local and are never committed.

### Stages

1. VRM: the intent, finding packages, the panel section and the host. Done:
   [report 135](../reports/renderer/135-2026-12-26-kumihimo-vrm.md).
2. MMD: the Jolt script, the host and the physics admission list. Done:
   [report 136](../reports/renderer/136-2026-12-26-kumihimo-mmd.md).
