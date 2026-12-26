# Inspector update cost in the Kumihimo hosts

Date: 2026-12-26. Windows x86_64, MSVC, Release, OpenUSD 26.08 through the
existing `usd` and `lookdev` runtimes; NVIDIA RTX A5000. Kumihimo v0.11.0.
Native presentation scale was 1.

## Scope

[Report 136](136-2026-12-26-kumihimo-mmd.md#cost) measured an Inspector update
of 7 to 8 ms with a dense MMD model playing and every section open. The panel
rebuilt each list every frame, and since some number in it always differed,
Kumihimo composed the workspace again every frame.

- **Rate:** measurements and lists of evaluated values now refresh ten times a
  second. The Timing tables keep their own rate, four times a second.
- **Input:** any input except a pointer passing over refreshes them with the
  next frame, and so does a drag that edits a value.
- **Every frame, as before:** errors, the scene and path, the time slider, the
  Play label and the shadow view pictures.
- **Closed sections:** the Morphs and Materials lists are not built while
  their section is closed.
- **Notes:** the avatar runtime's notes are listed again only when they change.
- **Scripted runs:** `--smoke` refreshes every frame, as its checks compare
  values with the frame they belong to.

The panel is shared, so all three hosts have the change. The renderer and
Kumihimo are unchanged.

## Results

| Check | Result |
| --- | --- |
| `kumihimo-mmd` CTests | 46/46 |
| `kumihimo-vrm` CTests | 46/46 |
| `kumihimo-usd` CTests | 42/42 |
| Smoke with YYB Hatsune Miku, by hand | passed |

The panel test now also checks that measurements hold without a refresh, that
a passing pointer does not refresh them, that input does, and that an error
shows at once. The refresh by an editing drag has no test of its own. The
viewport and WebGPU suites were not run: none of their code changed.

### Cost

YYB Hatsune Miku, `--measure` (not paced by the display), 1000 x 1300 window,
4x, 400 frames after 60. The host before and after the change ran alternately,
two runs each. Milliseconds, GPU handoff path, playing:

| Quantity | Before | After |
| --- | --- | --- |
| Every section open: update, mean | 7.72, 7.39 | 1.70, 1.73 |
| Every section open: update, p95 | 10.21, 9.55 | 6.21, 6.38 |
| Every section open: host frame, median | 37.19, 33.83 | 22.33, 22.26 |
| Default sections: update, mean | 1.47, 1.29 | 0.18, 0.21 |
| Default sections: host frame, median | 10.80, 9.72 | 7.93, 8.46 |

- **The frame gains more than the update:** the runtime ticks at 120 Hz, so a
  shorter frame also has fewer ticks to catch up with.
- **On the readback path** with every section open, the update's mean went
  from 8.27 and 7.77 to 3.41 and 3.27, and the frame's median from 58.80 and
  59.58 to 48.59 and 47.65. Its default-section frame times varied too much
  between runs to compare.
- **Paused,** every section open, three runs each on the handoff path: the
  update's mean went from 4.68 to 8.53 before, to 0.36 to 0.39 after.
- **Paced by the display,** playing with every section open, one window of
  each showed 29 fps before and 42 fps after, with the same sections and
  values laid out alike.

## Limits

- A frame that refreshes still costs about what every frame did, 5 to 6 ms with
  every section open. That is what keeps p95 high.
- YYB Hatsune Miku playing with every section open still does not hold 60 fps.
- Numbers in the Inspector can be up to 0.1 s old while nothing is touched.
- The cost was measured with one model, in the MMD host only.
