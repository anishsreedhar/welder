# Project Settings

Open **Edit > Project Settings**, or press **S** over the Node Graph. The panel keeps the reference's six tabs and adds an Audio tab for the integrated comp soundtrack, with compact right-aligned labels, numeric rulers, format menu, view table, color graph and lower resize handle. Project changes are undoable and saved with the composition. The application remains **0.2.6 / PFX Build 001**.

## Root

Name, project directory, Script Directory, comments, connection locking, frame range and range locking, FPS, full-size format and viewer proxy scale are available. Format names and dimensions occupy separate menu columns. The format menu includes the standard video, film, square, LatLong and CubeMap sizes. **new**, **edit** and the **=** button open the format editor; **delete** removes a custom preset. Existing compositions retain their dimensions until a format is explicitly selected.

The name field edits project metadata; it does not rename or overwrite a file. Use **Save As** to save a composition under a different filename. **Script Directory** sets the project directory to the current composition's folder. Connection locking prevents new connections and disconnections through the graph connection API.

![Root](screenshots/project-settings/root.png)

## Color

Working space and default file transforms use the installed color backend. The lower graph plots the selected transform into the project's working space, with separate RGB curves; **reset** clears that inspection selection. Thumbnail transform changes refresh the node graph's postage stamps. Explicit node color-space selections take precedence over project defaults.

8-bit files use the existing integer-space setting. Separate 16-bit defaults apply to integer PNG/TIFF reads and integer writes above 8 bits. Log defaults apply to DPX; floating-point defaults apply to float formats. Unset values preserve the previous per-format behavior. **Reload Config** invalidates cached color transforms on builds with OpenColorIO.

The Windows package includes **OpenColorIO 2.5.2**, linked statically. Choose **OCIO** to use built-in ACES configs or a custom `.ocio` file. The ACES menu lists configs from registered local folders. **Built-in configs** exposes the library's versioned Studio/CG configs. The panel reports the actual config version, and color-space menus come from that config. Viewer display transforms use OCIO's GPU shader and LUTs; Read/Write and OCIO nodes use its CPU processors. Native mode remains available and saved project values are preserved. External monitor output remains unavailable.

![Color](screenshots/project-settings/color.png)

## Views

Add/remove views, reorder them, double-click a name to rename it, and click its color stripe to edit the color. At least one view is retained. Stereo setup creates left/right views. The hero selection resolves `%V` to the full view name and `%v` to its initial in file paths. Deleting or renaming the hero updates that selection. Per-view Viewer buttons and view color decoration are not implemented and remain disabled.

![Views](screenshots/project-settings/views.png)

## Python, Font and User

The three Python fields retain onScriptLoad/onScriptSave/onScriptClose code. They do **not** automatically execute code from a loaded composition. Right-click a nonempty field and choose **Run now** for deliberate execution in Welder's script runner; Nuke Python APIs are not provided. Existing Write-node Python permissions remain unchanged.

The Font tab selects a project font directory and whether system fonts appear in text-node font lists. Relative folders resolve through the project directory. **Rescan font paths** refreshes the project list and text rendering. The bundled fallback remains available when system fonts are excluded; projects without a custom folder retain their previous default font.

The User tab stores EXR approval and review-status metadata. It does not silently authorize or block a render. No shot-specific approval or filenames from the reference images are installed as defaults.

Live Groups, a separate proxy format and size-dependent Read proxy selection are not implemented; those reference controls are disabled. Existing Read-node proxy-file behavior and viewer scale remain available.

![Python](screenshots/project-settings/python.png)
![Font](screenshots/project-settings/font.png)
![User](screenshots/project-settings/user.png)

## Validation

Regression coverage includes composition round trips, old-project defaults, connection locking, view filename tokens, malformed optional values, supported native transforms, actual PNG/TIFF/EXR Read pixels, explicit Read overrides and the bundled font fallback. All six tabs are captured from the rebuilt Windows editor with isolated settings. Validation passed: **45,705 renderer checks, zero failures**, **101 Preferences checks**, all six Project Settings captures, real User/Font/Views edits and saves, Save while typing, the existing Preferences visual suite, and editor smoke tests. OCIO validation additionally compares real Viewer GPU pixels with CPU transforms for the built-in ACES/native modes and every config in the supplied four-config library, exercising the referenced LUT files.


## Building OpenColorIO on Windows

Use the same LLVM-MinGW compiler as the Welder build. Put `clang`, `clang++`, `llvm-ar`, CMake and Ninja on PATH, then run:

```powershell
python tools/build_ocio_windows.py build/deps/src build/deps/ocio-win
cmake -S . -B build/local -DSTRATA_OCIO_DIR="$((Resolve-Path build/deps/ocio-win).Path)"
cmake --build build/local --parallel 8
```

The helper downloads the same pinned sources used by `tools/build_ocio.sh`, builds them inside the selected directories and detects a suitable worker count at runtime. No system-wide installation or personal compiler paths are added to the repository. ACES configs are embedded in OpenColorIO, so the application does not need an external config download to use the built-in choices. Custom configs still require their referenced LUT files.


## Config folders and older ACES configurations

Use **OCIO config > Add config folder...** to register a local config library. Welder discovers `.ocio` files directly inside that folder and `config.ocio` files inside its immediate subfolders, without scanning LUT or Python folders. The folder list is stored in local Preferences (`ocio_config_paths`), not in source code. Discovered ACES configs appear under **ACES**; a discovered **nuke-default** config appears at the menu's top level. Embedded configs remain available under **ACES > Built-in configs**. The selected config's short name appears in the field.

Selecting a config preserves valid color-space selections and resolves unavailable ones against its own scene-linear, matte-paint, texture-paint, compositing-log and color-picking roles. The color-space menus expose those roles plus a **Colorspaces** submenu. A config's own curve/LUT definitions take precedence over native shorthand. Existing saved compositions retain their selected config; Preferences defaults apply to new compositions. Referenced LUTs remain beside the supplied config in their original folder. No Python files in a config folder are executed.


![Supplied config menu](screenshots/project-settings/ocio-config-menu.png)

The startup untitled project applies loaded Project Defaults too. This is checked using an isolated copy of Preferences with ACES 1.2 selected; opening a saved comp or recovering an autosave retains the comp's own settings.


## Audio

The Audio tab selects the comp soundtrack, its start frame and gain, and mute. The track is played with the Viewer and shown as a timeline waveform. Movie Writes use the comp track unless the Write node specifies its own audio. Audio settings are saved with a selected track.
