# Accumulated Welder updates: review and screenshots

This branch contains the existing main history plus the latest local Preferences, Project Settings, text rendering and OpenColorIO work. It is published for review, without merging or creating a release. The Windows editor remains **Welder 0.2.6 / PFX Build 001**, using the existing `Welder.bat` launcher and `dist/Welder` package.

## What is included from earlier work

Earlier interface and node updates already present in main are retained through the integration base `4962ac4c1f362981333b3163e77b651d6052dc81`. They are not reintroduced as duplicate patches. This includes the accumulated node controls, Write-node format controls, timeline and Viewer work, and earlier rendering/compatibility fixes in the shared history. The latest main's audio, timecode, Cryptomatte and Blender exchange work is also retained.

In particular, main already contains the merged historical PR #6 (`a3b2c06`). This publication uses a separate pull request and does not merge or reopen that historical PR. Earlier screenshots and explanations remain in [Write controls and timeline](write-controls-and-timeline.md), [Preferences gallery](preferences-gallery.md), [text clarity](text-clarity.md), [PR #6 regression notes](PR6_REGRESSIONS.md), [ColorCorrect](COLORCORRECT.md), [Blur controls](BLUR-CONTROLS.txt) and [workspace/animation](WORKSPACE_AND_ANIMATION.md).

The new source commits add the following changes on top of that base. The intentional Build 001 pin follows the local project's explicit version policy, even though the integration base uses a later build number. No application version increase is requested or included.

## Preferences now control the editor

Preferences previously exposed controls that did not consistently affect the editor. The live bindings now apply graph background and overlay colors, node category colors and selection colors, fonts, label appearance, grid and tile sizes, connection arrow geometry and supported connection visibility. Active-render highlighting reads real rendering activity. Category matching is case insensitive and preserves explicit node tile colors.

Appearance settings feed UI color roles, fonts and selected text. Curve Editor and Dope Sheet colors use the same preference values. Compact controls keep their relative font sizing. OK applies and saves the draft; Cancel discards it. Unsupported controls remain disabled instead of implying functionality.

![Appearance preferences](screenshots/preferences/appearance.png)

![Node color preferences](screenshots/preferences/node-colors.png)

![Node graph preferences](screenshots/preferences/node-graph.png)

See [Preferences behavior](preferences.md) for the supported settings and persistence rules.

## Project Settings: reference layout with working controls

The panel uses compact labels, aligned value fields, numeric rulers, a format menu and the lower resize handle. The six reference tabs are present, with an Audio tab for the integrated soundtrack. Project edits participate in undo and composition saving.

| Tab | Working behavior |
| --- | --- |
| Root | Project metadata and directory, Script Directory, comments, connection lock, frame range and lock, FPS, format presets/custom formats and Viewer proxy scale. Editing the name changes metadata; Save As controls the actual saved file. |
| Color | Native/OCIO mode, config discovery and reload, working space, file-depth defaults, thumbnails and transform inspection graph. |
| Views | Add, remove, rename, reorder and color views; stereo setup and hero selection. File paths resolve `%V` and `%v` using the hero view. |
| Python | Store project callbacks; explicitly run a callback through its context menu. Imported callback text does not automatically execute. Nuke's Python API is not supplied. |
| Font | Project font path, system-font inclusion and rescan feed the actual text font lookup, preserving existing fallback behavior. |
| User | Saved review and approval metadata. These fields do not grant permissions or automatically approve renders. |
| Audio | Soundtrack file, start frame, gain, mute and duration/error feedback, retaining the main branch's playback and movie output integration. |

![Root settings](screenshots/project-settings/root.png)

![Color settings](screenshots/project-settings/color.png)

![Views settings](screenshots/project-settings/views.png)

![Python settings](screenshots/project-settings/python.png)

![Font settings](screenshots/project-settings/font.png)

![User settings](screenshots/project-settings/user.png)

![Audio settings](screenshots/project-settings/audio.png)

External monitor output, Live Groups, separate proxy-format rendering and size-dependent Read proxy policy remain unavailable. Their controls do not claim support. See [Project Settings](project-settings.md) for detailed behavior.

## OpenColorIO and local config libraries

The verified Windows package statically links **OpenColorIO 2.5.2**. Registered local config folders populate the ACES/config menus, alongside built-in configs and custom config selection. Menus use the actual config's roles and color spaces; the panel reports its version. The registry scans `.ocio` files and immediate child `config.ocio` files without executing files found beside them.

CPU processors handle image transforms; the Viewer uses OCIO GPU shaders and LUTs. Config reload invalidates cached transforms. Config-defined names take precedence over native shorthand. Existing native behavior and saved valid working spaces are preserved; missing values use the loaded config's available roles. Separate integer-depth, log and floating-point defaults feed file handling, and thumbnail changes refresh graph images.

![Registered OCIO config menu](screenshots/project-settings/ocio-config-menu.png)

Four locally supplied configs were exercised: `aces_1.2`, `fn-nuke_cg-config-v1.0.0_aces-v1.3_ocio-v2.1`, `fn-nuke_studio-config-v1.0.0_aces-v1.3_ocio-v2.1` and `nuke-default`. Their config/LUT files remain external and are not uploaded in this PR. Config roots are user preferences; the shared source contains no personal config paths. The Windows dependency builder discovers local tools/resources rather than committing machine-specific paths.

## Compatibility retained during integration

The latest main integration retains Write-node Python permission checks and the legacy Blur mask behavior. Existing Save As/autosave protections, source-channel checks, custom matte handling, path mappings and background-worker handling remain covered by the shared regression suites. The integration also preserves both mapped/relative project paths and hero-view token resolution. No imported script automatically receives Python execution permission.

## Validation

The following results were obtained against the integrated source and installed Windows package before this documentation-only publication. Screenshots above were recaptured from that installed editor using isolated review settings and a synthetic composition/audio file.

| Check | Result |
| --- | --- |
| Engine regression suite | 45,705 checks, zero failures |
| Preferences persistence, validation, path mapping and related regression suite | 101 checks passed |
| Transfer/color tests | 74 checks passed |
| Nuke importer tests | 75 tests completed successfully; one optional test skipped |
| Blender exchange tests | Five tests passed with installed Blender |
| Live Preferences UI | Graph/arrow colors and geometry, visibility, bounding-box display, node colors, curve/dope colors, font, OK/Cancel and persistence passed |
| Project Settings UI | Tab captures, Views/Font/User edits, save and save-while-typing checks passed |
| Audio UI | File selection and saved mute state passed |
| OCIO library | Four config loads and CPU/GPU transform parity passed |
| OCIO Viewer | Native and ACES display results matched CPU reference results |
| Windows editor smoke | Rebuilt editor and installed package passed |
| Package identity | Existing executable names retained; installed executables matched built hashes; version 0.2.6 / Build 001 |

The final documentation commit changes screenshots and review notes only. It does not change the tested production source. GitHub's automatic build and secret checks run separately when the pull request opens; local results do not imply those remote jobs have completed.

This publication contains shared source, tests, documentation and screenshots. Generated build directories, executable packages, user settings, personal shortcuts and external OCIO libraries are excluded. The same local Windows package has already been refreshed and verified; no separate application name or new release package is created by publishing this branch.
