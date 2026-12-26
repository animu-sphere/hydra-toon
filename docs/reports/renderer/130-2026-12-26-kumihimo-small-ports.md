# Kumihimo host: texture transforms, MMD tints and the remaining counters

Date: 2026-12-26. Windows x86_64, MSVC, Release, OpenUSD 26.08 through the
existing `lookdev` runtime; NVIDIA RTX A5000. Kumihimo v0.11.0, the pin of
[report 129](129-2026-12-26-kumihimo-v0110.md). Native presentation scale
was 1.

## Scope

The first item of report 129's
[suggested order](129-2026-12-26-kumihimo-v0110.md#suggested-order): native
features that the opt-in, non-installed Kumihimo host could add by itself.
No renderer code changed.

| Section | Added |
| --- | --- |
| Materials, MToon | A table of the nine textures (base, emission, normal, shade, shift, MatCap, rim, outline width, UV animation mask). The chosen row's offset, rotation (radians) and scale are typed and committed with Enter |
| Materials, other models | The base, emission and normal textures with their transforms; for MMD also the multiply and add tints of the texture, sphere and toon. Listed only: `toon-viewport` does not edit them either |
| Draws | Mesh parts, MToon parts, MMD parts and those with an edge, skinned parts, materials by model, textures |
| Session | Swapchain recreates and MSAA sample changes |

A transform edit is a material override like the section's other values, so
Release material override undoes it.

The counts are `toon-viewport`'s own: `SceneCounts` and `CountScene` moved
from its `overlay.hpp` and `main.cpp` to `scene_counts.hpp` and
`scene_counts.cpp`, which both hosts compile. The viewport's behaviour is
unchanged.

## Commands and results

```powershell
ost build --profile lookdev --intent kumihimo-usd --jobs auto
ost build --profile lookdev --intent viewport-usd --jobs auto
ctest --test-dir build/cy2026-windows-x86_64-py313-lookdev--kumihimo-usd -j 6
ctest --test-dir build/cy2026-windows-x86_64-py313-lookdev--viewport-usd -j 6
```

| Suite | Result |
| --- | --- |
| `kumihimo-usd` | 42 of 42 passed |
| `viewport-usd` | All 75 passed, over two runs. The first ran without the USD runtime's `bin` and `lib` on `PATH`: eight `toon-viewport` tests failed, seven of them with 0xc0000135 (DLL not found), and two that depend on them were skipped. Tests 17–26, which include those ten, passed with the runtime on `PATH` |

`toon-kumihimo-panel` adds these contracts:

- Choosing a texture edits nothing. A committed value changes the chosen
  texture's transform alone, including after another row is chosen.
- An MMD material lists its texture transforms and tints.

The smokes check that a resize counts a swapchain, that switching MSAA and
back counts two changes, and that the stage's skinned parts and materials are
counted.

AliciaSolid (outside the repository), imaged as MToon through the VRM plugins,
was driven in the host by its window's own input. On one material, a base
offset U of 0.3 and scale U of 3 changed 2550 pixels of the avatar's 540 x 700
region (difference above 4). Release returned that region to the original
image exactly.

## Limits

- The numbers in the Texture column are resident texture ids, and may differ
  between runs of the same stage.
- The avatar check covered the base texture of one MToon material. MMD rows
  were checked in the window-free test only.
- The Inspector's update time was not measured again.
- Native scales other than 1, other GPUs and other platforms were not
  exercised.

The rest of report 129's inventory is unchanged, and its next item is draw and
GPU statistics by pass in `OffscreenStatistics`.
