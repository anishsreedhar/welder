# Plate and render QC

`welder qc` checks an image sequence, or any node in a comp, for the problems that get plates
and renders sent back: bad values, flicker, repeated, soft or noisy frames, stuck pixels,
compression blocking and missing frames. It prints what it found, writes an HTML report with
charts and a JSON report for pipelines, and exits 1 when there are errors, so it can gate a
delivery or a farm job.

The **QCCheck** node does all of it inside the editor: add it after a Read, and its panel checks
the shot, lists the problems (click one to go to its frame), repairs them and checks the repairs.
See "In the editor" below. The command line does the same for batch and farm work.

## In the editor

1. Select the Read, press **Tab**, type `QCCheck`, press **Enter**, and open its panel.
2. Under **Check**, say what the shot should be: colour space ("any" only checks that every frame
   agrees), frame rate and frame range (the project's unless you change them). They're saved with
   the comp.
3. Press **Check shot**. It runs in the background (progress bar, **Stop**); you can keep working.
4. **Results** lists every problem, red for errors and orange for warnings. Click one to go to its
   frame and view this node: broken pixels show magenta, hot / stuck / dead pixels green.
   **Save report** writes the HTML report and opens it in your browser.
5. Under **Repair**, choose what to repair and press **Repair**. The repair nodes go into the
   graph after the Read, in a green backdrop, and everything that used the Read now uses the
   repaired frames. Their grain is matched, the result is checked, and each problem is marked
   **fixed** or **remaining**. **Ctrl+Z** removes the repairs.
6. Check each repaired frame by eye (click its row), then render your comp as usual.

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
| `--colorspace` | | the colour space the shot should be in: `ACEScg`, `ACES2065-1`, `Rec.709`, `Rec.2020`, `P3-D65`, `DCI-P3`, `ARRI Wide Gamut 3` / `4`, `S-Gamut3.Cine`, `REDWideGamutRGB` (or a name as your files tag it) |
| `--fps` | | the frame rate the shot should be |
| `--range` | | the frames the shot should cover, e.g. `1001-1100` |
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
| `colorspace` | error | a frame in another colour space than the rest, or the shot not in the one `--colorspace` names; a warning when the files don't record one and one was asked for |
| `fps` | error | a frame at another frame rate than the rest, or the shot not at `--fps`; a warning when the files don't record one and one was asked for |
| `range` | error / warning | frames of `--range` missing at the head or tail (error), or frames beyond it (warning: handles?) |
| `timecode` | warning | a frame's timecode isn't one on from the frame before: dropped or repeated source frames, or a cut |

The colour space comes from the files' metadata: an EXR's chromaticities (the primaries, matched to
the spaces listed under `--colorspace`), its ACES container flag, or a colour space tag such as
`oiio:ColorSpace`. The frame rate and timecode come from the EXR header or DPX header. QC can't
tell a colour space from the pixels themselves: a file with no metadata is reported as unconfirmed.

Coordinates are pixels from the bottom-left corner, as everywhere in Welder.

## Repairs (`--fix`, `--render`)

Repaired sequences use float EXR. Each repair that needs masks gets a separate folder so earlier repairs keep their masks.

```
welder qc plate.####.exr --fix                     # write a repair comp to check in the editor
welder qc plate.####.exr --render --html qc.html   # ...and render it, then check the repaired frames
```

`--fix` writes `qc_repair/repair.weld` beside the plate (`--fix-dir` to choose): a comp built from
Welder's own nodes, each limited to the frames and pixels that need it, ending in a Write of the
repaired sequence. It never writes over the original. Open it in Welder to check or adjust any
repair before rendering. `--render` renders it and runs QC on the result; the report then shows
each issue as fixed or remaining, and anything new the repairs introduced. The command exits 0
when the repaired frames pass.

| Issue | Repair |
| --- | --- |
| `nan`, `inf` (a few pixels) | NaNKiller makes them safe, Inpaint fills them from around them (NaNKiller's bad-pixel mask) |
| `nan`, `inf` (over 1024 pixels: a failed tile) | the frame is rebuilt from its neighbours |
| `missing`, `duplicate`, `soft`, a lone `black` frame | rebuilt by OFlow (`--rife`: RIFE) from the nearest good frames either side, then regrained |
| `stuck_pixel`, `dead_pixel`, `hot_pixel`, `dark_pixel` | Inpaint through a mask sequence written to `qc_repair/masks/` (each pixel and the ring around it) |
| `flicker` | Deflicker (global), its amount keyed to 1 on the flicker frames only |
| `format` | Reformat to the shot's format |
| `negative` | left (often valid scene-linear data); `--fix-negatives` replaces them with NaNKiller |
| `blocking`, `clipped` | not repaired: the detail is gone, the report asks for a new plate or render |
| `noise` (on its own), `channels` | not repaired: the report says what to check |
| `colorspace`, `fps`, `range`, `timecode` | not repaired: these need the right files (or a decision): the report says what to ask for |

Rebuilt frames lose grain (interpolation averages two frames' grain), so the repair comp has a
`Regrain` node on them. `--fix` sets its intensity by measuring: it renders a rebuilt frame with no
grain and with a test amount, and solves for the amount that matches the shot's noise level.

`--no-fix flicker,hot_pixel` leaves those checks alone (`hot_pixel` covers every pixel repair,
`nan` covers `inf`).

Check the repaired frames by eye too: a rebuilt frame on fast or tangled motion can show
interpolation artifacts that QC's measures don't see, and a gap of more than 3 frames is flagged in
the plan.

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
