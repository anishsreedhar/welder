// BlenderRender: renders frames with the artist's own Blender (Cycles / EEVEE /
// Workbench), in the background, through blender/strata_bridge.py.
//
// Inputs: cam (a Camera / CameraTracker: rendered through it, matched exactly),
// scn (Welder geometry: cards, meshes, ReadGeo; exported with its textures as
// visible objects, shadow catchers or holdouts). A .blend file is optional;
// without one the scene holds only what Welder sends.
//
// Each frame becomes a multilayer EXR in a cache keyed by everything that
// affects it, so a frame renders once. Asking for a frame starts Blender on it
// and the next few (frames_ahead) in one process; the node waits only for the
// frame it needs. Passes come back as Welder channels:
//   Combined -> R G B A        Depth -> depth.Z (1 / distance, like ScanlineRender)
//   Normal -> N.X N.Y N.Z      Position -> P.X P.Y P.Z    (Welder's Y-up world)
//   Vector -> forward.u forward.v (pixels to where the point is next frame),
//             backward.u backward.v (to where it was the frame before)
//   Mist -> mist.Z             Shadow Catcher -> shadow.R G B
//   others -> lower-case pass name, e.g. diffdir.R, emit.G, ao.B, cryptoobject00.A
#pragma once

#include <string>
#include <vector>

#include "../core/Image.h"
#include "Geo.h"

namespace strata::blender {

// Where Blender is looked for, in order:
//   1. `hint`, the node's "blender" knob
//   2. the Preferences path (setPreferredBlender; the editor sets it)
//   3. $STRATA_BLENDER
//   4. the newest install in the usual places (Program Files, LocalAppData, Steam; /Applications; ~ and /opt)
//   5. `blender` in PATH
// A path in 1-3 may name blender.exe, the folder holding it, or (with no folder) a program in PATH. One that
// doesn't exist is skipped, and said so in `skipped`, so a stale knob never hides a working Blender.
struct BlenderLookup {
    std::string exe;                   // "" when none was found
    std::string from;                  // "node", "preferences", "STRATA_BLENDER", "installed" or "PATH"
    std::vector<std::string> skipped;  // e.g. "the node's blender path D:/x/blender.exe doesn't exist"
};
BlenderLookup locateBlender(const std::string& hint);
// locateBlender(hint).exe
std::string findBlender(const std::string& hint);
// The Preferences path ("" = none). Safe to call from any thread.
void setPreferredBlender(const std::string& path);
std::string preferredBlender();
// "<what> needs Blender, and none was found" with what was tried and how to set it.
std::string notFoundMessage(const std::string& what, const BlenderLookup& l);
// The skipped paths and what was used instead, for a node's status ("" when nothing was skipped).
std::string skippedNote(const BlenderLookup& l);
// Prints skippedNote once per distinct message to stderr (batch renders), prefixed with `who`.
void warnSkipped(const std::string& who, const BlenderLookup& l);
const char* bridgeScript();

// Passes by the names the node's knobs use (depth normal vector position mist
// diffuse glossy transmission emission environment ao shadow cryptomatte).
ChannelSet channelsFor(const std::vector<std::string>& passes);
// Rename Blender's EXR channels to Welder's (and convert depth / normals /
// positions to Welder's conventions). `out` has channelsFor(passes).
void mapChannels(const Image& exr, Image& out);

// What the running Blender processes are doing (their last progress lines), "" if none.
std::string activity();
std::string cacheDir();
// Delete every cached frame (and stop running renders); returns the bytes freed.
uintmax_t clearCache();

// Welder world (Y up) -> Blender world (Z up).
geo::M4 toBlender(const geo::M4& m);

}  // namespace strata::blender
