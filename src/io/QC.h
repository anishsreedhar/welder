// Automated plate and render QC (`welder qc`, the QCCheck node; repairs: QCRepair.h).
//
// Each frame is measured on its own (bad values, black frames, clipped highlights, hot and dead
// pixels, sharpness, noise, compression blocking), then the frames are compared with each other
// (flicker, repeated frames, soft frames, noise jumps, pixels stuck across the shot, format and
// channel changes, missing frames). Coordinates are Welder's: (0,0) is the bottom-left pixel.
#pragma once

#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "../core/Node.h"

namespace strata::qc {

struct Options {
    double flickerPercent = 3.0;   // a frame's brightness off its neighbours' median by more than this (%)
    double softPercent = 30.0;     // sharpness this far (%) below the shot's median: a soft frame
    double noisePercent = 40.0;    // noise this far (%) off the shot's median: a grain / noise jump
    double blockiness = 1.35;      // 8x8 block-edge energy / interior energy above this: compression blocking
    double clipPercent = 0.5;      // more than this % of pixels sitting at the frame's maximum: clipped
    double outlierRatio = 4.0;     // hot pixel: brighter than every neighbour by this factor (dead: darker)
    double outlierFloor = 0.05;    // ...and by at least this much (linear), so noise in the blacks isn't counted
    double stuckPercent = 50.0;    // an outlier at the same pixel in this % of frames: a stuck / dead sensor pixel
    bool negativesAreErrors = false;  // negative RGB is common in scene-linear plates: a warning by default
    int maxPixelsListed = 20;      // per frame, per kind
    // What the shot should be (empty / 0: not checked against, only for consistency across frames)
    std::string expectColorspace;  // "ACEScg", "ACES2065-1", "Rec.709", "Rec.2020", "P3-D65", "ARRI Wide Gamut 3", ...
    double expectFps = 0;
    long expectFirst = 0, expectLast = -1;  // the frame range the shot should cover (last < first: not checked)
};

// The colour spaces QC recognises from an EXR's chromaticities (what the menus offer).
const std::vector<std::string>& knownColorspaces();

struct PixelHit {
    int x = 0, y = 0;
    float value = 0;
};

// What one frame measured.
struct FrameStats {
    long frame = 0;
    std::string source;            // file path or node name
    bool ok = false;               // read / rendered
    std::string error;             // why not
    int width = 0, height = 0;     // the format
    Box bounds;                    // the data window
    ChannelSet channels;
    long long pixels = 0;
    long long nan = 0, inf = 0, negative = 0;
    std::set<std::string> nanChannels, infChannels;
    double meanLuma = 0, minLuma = 0, maxLuma = 0;
    double clippedPercent = 0;     // pixels at the frame's maximum value
    double sharpness = 0;          // mean |Laplacian| of display-encoded luma (high-frequency energy)
    double noise = 0;              // estimated noise sigma (Immerkaer), display-encoded luma
    double blockiness = 1;         // energy on 8-pixel block edges / elsewhere (1: no blocking)
    long long hotPixels = 0, deadPixels = 0;
    std::vector<PixelHit> hot, dead;  // the first few
    std::vector<float> thumb;      // 32x18 luma, for repeat detection
    // from the file's metadata (applyMetadata)
    std::string colorspace;        // recognised name, the tag as written, or "" (none)
    std::string colorspaceFrom;    // "chromaticities", "ACES container", or the attribute's name
    double fps = 0;                // 0: the file doesn't say
    std::string timecode;          // "HH:MM:SS:FF" (";" before FF: drop frame), or ""
};

// Fill a frame's colour space, frame rate and timecode from its metadata, in the form a Read node
// gives it (Node::metadata: "exr/<attribute>", "timecode", "fps").
void applyMetadata(FrameStats& s, const json& md);
// The same metadata from a file read directly (ExrFile::attributes).
json metadataOf(const json& exrAttributes);
// The file a frame comes from when it isn't on disk ("" when it is, or isn't a file): a Read shows a
// stand-in for a missing frame (black, a checkerboard, the nearest frame), which QC must not measure.
std::string missingFile(const json& md);

struct Issue {
    long frame = 0;                // 0 with allFrames: a whole-shot issue
    bool allFrames = false;
    std::string check;             // "nan", "flicker", "duplicate", ...
    std::string severity;          // "error" | "warning"
    std::string message;
    int x = -1, y = -1;            // where, when it's a place
    std::string fix;               // the repair --fix set up for it, or why it needs a person (io/QCRepair.h)
    bool fixable = false;          // --fix repairs it
    std::string after;             // after --render: "fixed" | "remaining"
};

struct Report {
    std::string source;
    std::vector<FrameStats> frames;
    std::vector<Issue> issues;
    int errors = 0, warnings = 0;
    bool pass() const { return errors == 0; }
    std::string repairComp;          // --fix: the repair comp written
    std::string repairedPattern;     // --fix: where the repaired frames go
    std::vector<long> rebuilt;       // --fix: frames rebuilt from their neighbours (regrained to match)
    std::shared_ptr<Report> after;   // --render: the repaired frames, checked again
    json toJson() const;
    std::string toHtml() const;    // a self-contained page: summary, charts, issue list
};

// Measure one frame. `fmt` is the display window (the frame's resolution).
FrameStats analyzeFrame(const Image& img, const Format& fmt, const Options& o = {});

// Compare the frames with each other and list every issue (per-frame and across the shot).
Report buildReport(std::vector<FrameStats> frames, const std::string& source, const Options& o = {});

// For the QCCheck node: the per-pixel tests (outlier against the 8 neighbours).
inline float lumaOf(const float* p, int r, int g, int b) {
    const float R = r >= 0 ? p[r] : 0, G = g >= 0 ? p[g] : 0, B = b >= 0 ? p[b] : 0;
    return 0.2126f * R + 0.7152f * G + 0.0722f * B;
}

}  // namespace strata::qc
