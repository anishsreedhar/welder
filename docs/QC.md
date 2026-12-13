# Plate and render QC

`welder qc` checks an image sequence, or any node in a comp, for the problems that get plates
and renders sent back: bad values, flicker, repeated, soft or noisy frames, stuck pixels,
compression blocking and missing frames. It prints what it found, writes an HTML report with
charts and a JSON report for pipelines, and exits 1 when there are errors, so it can gate a
delivery or a farm job.

The **QCCheck** node shows the per-pixel problems in the viewer while you work.

## Command line

```
welder qc plate.####.exr                                # every frame found on disk; gaps show as missing
welder qc plate.%04d.exr -f 1001-1100 --html qc.html     # a range, with a report
welder qc --comp shot.weld --node Write1 -f 1001-1100 --json qc.json   # what a node renders
```

| Option | Default | Meaning |
| --- | --- | --- |
| `-f`, `--frames` | every frame on disk (comp: its frame range) | frames to check: `1001-1100`, `1001-1100x2`, `1,5,9` |
| `--html` | | write a self-contained HTML report |
| `--json` | | write a JSON report (per-frame measures and the issue list) |
| `--flicker` | 3 | flag a frame whose brightness is this % off the frames around it |
| `--soft` | 30 | flag a frame this % less sharp than the shot's median |
| `--noise` | 40 | flag a frame whose grain / noise level is this % off the shot's median |
| `--blocking` | 1.35 | flag compression blocking above this block-edge energy ratio |
| `--clip` | 0.5 | flag more than this % of pixels sitting at the frame's maximum |
| `--outlier` | 4 | hot / dead pixel: this many times brighter (darker) than every neighbour |
| `--negatives-are-errors` | off | treat negative RGB as an error (a warning by default: common in scene-linear plates) |
| `-q`, `--quiet` | | print only the issues and the result |

Exit codes: 0 no errors (warnings allowed), 1 errors found, 2 bad arguments.

## What it checks

| Check | Severity | How |
| --- | --- | --- |
| `missing` | error | a file that isn't there or can't be read, a node that fails to render |
| `format` | error | a frame with a different resolution from the first |
| `channels` | warning | a frame with different channels from the first |
| `nan`, `inf` | error | NaN or infinite values in any channel |
| `stuck_pixel`, `dead_pixel` | error | the same pixel is a hot (dead) outlier in at least half of the frames |
| `negative` | warning | pixels with negative RGB |
| `black` | warning | an all-black frame |
| `clipped` | warning | many pixels at exactly the frame's maximum value (a flat frame is ignored) |
| `hot_pixel`, `dark_pixel` | warning | one frame's fireflies and dropouts: brighter (darker) than all 8 neighbours by `--outlier` and by at least 0.05 |
| `flicker` | warning | a brightness spike or dip against the two frames either side (a fade doesn't count: it doesn't come back) |
| `duplicate` | warning | a frame identical to the one before (plates have grain, so a repeat is a stuck frame) |
| `soft` | warning | high-frequency energy (mean absolute Laplacian of the display-encoded luma) well below the shot |
| `noise` | warning | estimated noise sigma (Immerkær's method) well off the shot: a grain mismatch, a denoised or re-encoded frame |
| `blocking` | warning | 8x8 codec blocking: the capped mean step across block edges against each of the other seven positions in the block |

Coordinates are pixels from the bottom-left corner, as everywhere in Welder.

## QCCheck node

Put it after any node and view it. Problem pixels are painted; everything else passes through.

| Knob | Default | Paints |
| --- | --- | --- |
| `highlight` | on | off: the node passes its input through untouched |
| `nan` | on | NaN and infinite values, magenta |
| `negative` | on | negative RGB, blue |
| `over` | 0 (off) | any RGB above this value, red |
| `outliers` | on | hot pixels, fireflies and dead pixels, green |
| `outlier_ratio`, `outlier_floor` | 4, 0.05 | as `--outlier` and its floor |

The checks across frames (flicker, repeats, soft and noisy frames, stuck pixels) need the whole
shot, so they're in `welder qc` only.
