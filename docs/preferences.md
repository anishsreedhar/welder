# Preferences

Open **Edit > Preferences** or press **Shift+S**. Welder 0.2.6 / PFX Build 001 retains its existing application and launcher names.

The dialog follows the supplied reference layout: a compact category tree, square value fields, ruler sliders, X checkboxes, inset color swatches, section rules, a light title bar, and fixed bottom actions. The 28 distinct pages cover General, project defaults, performance, behaviors, and panels. Smaller windows scroll the content within the dialog.

## Saving and cancelling

- **OK** validates and saves the draft, then applies supported changes.
- **Cancel**, Escape, and the close button discard the draft.
- **Restore Defaults** resets the draft; it only changes saved settings after OK.
- Font and color changes apply in the editor; UI scaling and startup settings apply on the next launch.
- Existing settings such as cache location, Python, MCP, update checks, network paths, and graph interaction remain available. Opening Preferences does not change them.

## Connected controls

General controls include idle/forced autosave intervals, an autosave filename template, cross-platform path substitutions, the channel warning threshold, and crash-report display. Templates support `${settings}`, `${cache}`, `${project}` and `${hash}`. The default hash separates projects with the same name, and autosave refuses to overwrite the open project itself. Path substitution uses the longest matching directory prefix and does not alter saved source paths.

Project defaults configure the working, integer-input and viewer color transforms for new compositions. Existing compositions retain their own settings. Hardware shows the detected compute device and controls GPU rendering. Cache budgets, background cache policy, undo depth, frame-server process limits, and render thread limits connect to their existing implementations.

Node controls include Merge's automatic A/B connection choice and Viewer open/close behavior. Startup controls select a saved workspace, the splash screen, and update checks. UI scaling follows the display automatically or uses a manual scale. Appearance includes installed fonts, font styles, interface colors and supported animation/cache colors.

Control Panels manages the panel limit, reopening order, and expansion to match selection. File Browser supports its recent-directory preference and the sequence filename style. Node Colors edits category/type matching and color swatches; explicit node-type matches take priority over category matches. Node Graph supports tile dimensions, grid display/snapping, node snapping, arrow dimensions/colors, dot size, label font, shading, and shaking to disconnect.

Script Editor connects its font, history, echo, and clear-after-success options. Viewer controls include floating new viewers and preserving zoom. Viewer Handles connects the 2D transform color/size and 3D camera interaction speed.

## Availability

This is a Welder preferences implementation, not a Nuke runtime. Unsupported controls remain visible in their reference pages but disabled, with an explanation on hover. These include stereo/multiview setup, media localization, Monitor Out/NDI/HMD, Tcl, analytics submission, separate per-node cache budgets, GPU device/cache-budget selection, image scopes, and several specialized handle/display options. They do not silently pretend to change renderer behavior. OpenColorIO controls depend on whether the application was built with OpenColorIO; this local build uses the built-in color transforms.

## Verification

- Full engine regression: **45,333 checks, zero failures**.
- Preferences validation/persistence/path-mapping tests: **22 passed**.
- All 28 distinct Preferences pages rendered without errors.
- Real editor interaction verified OK persists a panel limit of 17 and Cancel retains 17 after editing it to 23.
- Restore Defaults + Cancel preserves the saved value; Restore Defaults + OK saves the default.
- Cancelling a folder chooser retains a draft cache-budget edit (31 GB), which saves correctly afterward.
- Narrow-window layout checked at 700 x 550.
- Installed editor smoke test passed opening, rendering, playback, editing, painting, autosave and recovery.

![General Preferences](screenshots/preferences/general.png)
![Appearance](screenshots/preferences/appearance.png)
![Node Graph](screenshots/preferences/node-graph.png)

[Complete gallery: all 28 Preferences pages](preferences-gallery.md)


## Live graph and appearance controls

Confirm edits with **OK** to apply and save them. **Cancel** discards the draft; **Restore Defaults** changes the draft until OK is pressed.

- **Node Colors:** matching node types take priority over category rules; matching is case insensitive. Unmatched types use **All Others**, which also applies when autocolor is off. Explicit per-node tile colors remain overrides. Selected nodes and their input arrows have separate colors; deselect a node to see its normal tile color. Shade Nodes controls the gradient.
- **Node Graph:** the canvas, both grid dimensions, label family/bold/italic, generated labels, connector direction/deep/expression/link colors, connector width, input/output lengths, arrowhead dimensions and Dot size drive the actual graph. Connected-head picking, elbow-to-Dot picking and the middle-of-pipe insertion restriction affect the matching drag gestures. Overlay and elbow swatches color their interaction previews.
- **Node name background:** opacity of the colored name strip below postage stamps. Zero reveals the canvas color; one uses the solid node color.
- **Running operators:** the highlight follows active rendering tiles, including deep rendering, and clears when rendering finishes, is cancelled or fails.
- **Bounding-box warning:** warn when a node's reported bounding-box width or height exceeds its output format by more than the configured percentage. The Highlight swatch colors the outline and Line colors the diagonal marker. Information is collected by the editor's background information worker.
- **Appearance:** UI background/base/button/label/highlight roles, selected list/menu text, font family and styles apply throughout the editor, including compact node property panels. Compact reference controls retain their smaller relative font size while following font-family and size changes. Animated and current-key colors also affect the property fields/animation indicators and timeline markers. Playhead, In/Out, disk-cache and RAM-cache colors are independent roles.
- **Curve Editor / Dope Sheet:** background, timeline/ruler, text/shadow, frame labels, project range, current frame, selected, partially selected and unselected key colors are configurable. Partially selected keys are grouped Dope Sheet ticks where only some child curves are selected.
- **GL Color:** default unselected wireframe color in the 3D Viewer. It changes the editor display, not the rendered image.

**Clone-arrow controls remain disabled:** Welder does not yet implement node cloning, so there are no clone relationships to display. The tooltip states this explicitly.

The opt-in visual regression test uses isolated settings, real editor screenshots and input gestures. It verifies drawn colors, output connector geometry, compact node-panel fonts, animated fields, OK/Cancel and persisted defaults:

```text
python tests/preferences_ui_test.py <editor-executable> <output-directory>
```

It requires a native editor with a working OpenGL desktop. It does not alter the artist's settings or workspace.
