#include "QCRepair.h"

#include <algorithm>
#include <climits>
#include <cmath>
#include <filesystem>
#include <map>

#include "../core/Engine.h"
#include "Compare.h"
#include "ImageIO.h"

namespace strata::qc {

namespace {

namespace fs = std::filesystem;

// More bad pixels than this in a frame (a failed render tile, a dropout): the frame is rebuilt
// from its neighbours, which keeps real detail; fewer are filled from the pixels around them.
constexpr long long kLargeBadArea = 1024;

bool isPixelCheck(const std::string& c) { return c == "hot_pixel" || c == "dark_pixel" || c == "stuck_pixel" || c == "dead_pixel"; }

json keys(const std::vector<std::pair<long, double>>& k, const char* interp) {
    json a = json::array();
    for (auto& [f, v] : k) a.push_back(json::array({f, v}));
    return {{"keys", a}, {"interp", interp}};
}

}  // namespace

json planRepair(Report& r, const RepairOptions& o) {
    if (r.frames.empty()) throw std::runtime_error("nothing to repair: no frames");
    const long first = r.frames.front().frame, last = r.frames.back().frame;
    const FrameStats* ref = nullptr;
    for (auto& f : r.frames)
        if (f.ok) { ref = &f; break; }
    if (!ref) throw std::runtime_error("nothing to repair: no frame could be read");
    const int W = ref->width, H = ref->height;
    auto skipped = [&](const std::string& c) {
        // a check and its relatives: --no-fix hot_pixel also leaves the stuck ones, and so on
        if (o.skip.count(c)) return true;
        if ((c == "stuck_pixel" || c == "dark_pixel" || c == "dead_pixel") && o.skip.count("hot_pixel")) return true;
        if (c == "inf" && o.skip.count("nan")) return true;
        return false;
    };

    std::map<long, const FrameStats*> byFrame;
    for (auto& f : r.frames) byFrame[f.frame] = &f;
    auto isBlack = [&](long f) {
        auto it = byFrame.find(f);
        return it != byFrame.end() && it->second->ok && it->second->maxLuma < 1e-5;
    };

    // Frames to rebuild from their neighbours.
    std::set<long> rebuild;
    for (auto& i : r.issues) {
        if (i.allFrames || skipped(i.check)) continue;
        if (i.check == "missing" || i.check == "duplicate" || i.check == "soft") rebuild.insert(i.frame);
        if ((i.check == "nan" || i.check == "inf") && byFrame.count(i.frame)) {
            const FrameStats& f = *byFrame[i.frame];
            const long long values = f.nan + f.inf, perPixel = std::max<long long>(1, (long long)f.channels.size());
            if (values / perPixel > kLargeBadArea) rebuild.insert(i.frame);  // a failed tile: a whole area to rebuild
        }
        if (i.check == "black" && !isBlack(i.frame - 1) && !isBlack(i.frame + 1) && byFrame.count(i.frame - 1) && byFrame.count(i.frame + 1))
            rebuild.insert(i.frame);
    }
    std::vector<long> good;
    for (auto& f : r.frames)
        if (f.ok && !rebuild.count(f.frame)) good.push_back(f.frame);

    if (good.empty()) rebuild.clear();  // No neighbour is available. Keep local pixel repairs enabled.

    // Pixels to paint out: stuck ones on every frame, fireflies and dropouts on theirs.
    std::set<std::pair<int, int>> stuck;
    for (auto& i : r.issues)
        if (i.allFrames && (i.check == "stuck_pixel" || i.check == "dead_pixel") && !skipped(i.check)) stuck.insert({i.x, i.y});
    const bool paintHot = !skipped("hot_pixel"), paintDark = !skipped("dark_pixel");
    std::string maskPattern;
    long maskFrames = 0;
    for (auto& f : r.frames) {
        std::vector<std::pair<int, int>> pts(stuck.begin(), stuck.end());
        if (f.ok && paintHot)
            for (auto& h : f.hot) pts.push_back({h.x, h.y});
        if (f.ok && paintDark)
            for (auto& h : f.dead) pts.push_back({h.x, h.y});
        if (pts.empty()) continue;
        Image mask(Box(0, 0, W, H), rgbaChannels());
        for (auto& [x, y] : pts)
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx)
                    if (mask.bounds.contains(x + dx, y + dy)) {
                        float* p = mask.px(x + dx, y + dy);
                        p[0] = p[1] = p[2] = p[3] = 1;
                    }
        if (maskPattern.empty()) {
            // Preserve masks referenced by an earlier repair, including after an undo or a retry.
            fs::create_directories(o.dir);
            fs::path dir = fs::path(o.dir) / "masks";
            for (unsigned version = 2; !fs::create_directory(dir); ++version)
                dir = fs::path(o.dir) / ("masks_" + std::to_string(version));
            maskPattern = (dir / "qc_mask.####.exr").string();
        }
        Format fmt;
        fmt.width = W;
        fmt.height = H;
        WriteOptions wo;
        wo.exrType = ExrPixelType::Half;
        writeImage(compare::framePath(maskPattern, f.frame), mask, fmt, wo);
        ++maskFrames;
    }

    // What each issue gets.
    bool anyNan = false, anyFormat = false, anyFlicker = false, anyNeg = false;
    std::set<long> flickerFrames;
    for (auto& i : r.issues) {
        const std::string& c = i.check;
        i.fixable = false;
        if (skipped(c)) {
            i.fix = "not repaired (--no-fix)";
            continue;
        }
        if ((c == "nan" || c == "inf") && rebuild.count(i.frame)) {
            i.fixable = true;
            i.fix = "a large area: the frame is rebuilt from its neighbours (see below)";
            auto after = std::upper_bound(good.begin(), good.end(), i.frame);
            if (after != good.begin() && after != good.end())
                i.fix = "a large area: the frame is rebuilt by " + o.interpolator + " from frames " + std::to_string(*(after - 1)) + " and " +
                        std::to_string(*after);
        } else if (c == "nan" || c == "inf") {
            anyNan = true, i.fixable = true;
            i.fix = "filled from the pixels around them (NaNKiller, Inpaint)";
        } else if (c == "format") {
            anyFormat = true, i.fixable = true;
            i.fix = "reformatted to " + std::to_string(W) + "x" + std::to_string(H) + " (Reformat)";
        } else if (isPixelCheck(c)) {
            i.fixable = true;
            i.fix = "painted out from the pixels around it (Inpaint)";
        } else if (c == "flicker") {
            if (rebuild.count(i.frame)) {
                i.fixable = true;
                i.fix = "the frame is rebuilt (see its other issues)";
            } else {
                anyFlicker = true, i.fixable = true;
                flickerFrames.insert(i.frame);
                i.fix = "brightness matched to its neighbours (Deflicker)";
            }
        } else if (c == "negative") {
            if (o.fixNegatives) {
                anyNeg = true, anyNan = true, i.fixable = true;
                i.fix = "replaced from the pixels around them (NaNKiller)";
            } else {
                i.fix = "left: negative values are often valid scene-linear data (--fix-negatives replaces them)";
            }
        } else if (rebuild.count(i.frame) && (c == "missing" || c == "duplicate" || c == "soft" || c == "black" || c == "noise")) {
            auto after = std::upper_bound(good.begin(), good.end(), i.frame);
            const long a = after == good.begin() ? LONG_MIN : *(after - 1);
            const long b = after == good.end() ? LONG_MIN : *after;
            i.fixable = a != LONG_MIN || b != LONG_MIN;
            if (a != LONG_MIN && b != LONG_MIN) {
                i.fix = "rebuilt by " + o.interpolator + " from frames " + std::to_string(a) + " and " + std::to_string(b);
                if (b - a - 1 > 3) i.fix += " (a gap of " + std::to_string(b - a - 1) + " frames: check the motion)";
            } else if (i.fixable) {
                i.fix = "held from frame " + std::to_string(a != LONG_MIN ? a : b) + " (no good frame on the other side)";
            } else {
                i.fix = "no good frame to rebuild it from";
            }
        } else if (c == "missing") {
            i.fix = "no good frame to rebuild it from";
        } else if (rebuild.count(i.frame)) {
            i.fixable = true;
            i.fix = "the frame is rebuilt from its neighbours (see its other issues)";
        } else if (c == "blocking") {
            i.fix = "needs a new plate or render: detail lost to compression can't be recovered";
        } else if (c == "clipped") {
            i.fix = "needs a new plate: clipped highlights hold no detail to recover";
        } else if (c == "noise") {
            i.fix = "match by hand: Denoise to bring it down, or Grain / ScannedGrain to add it back";
        } else if (c == "colorspace") {
            i.fix = "not repaired: set the Read's colour space to what the plate really is, or ask for the plate in the right one";
        } else if (c == "fps") {
            i.fix = "not repaired: metadata only - check with production whether the shot is really at this rate";
        } else if (c == "range") {
            i.fix = "not repaired: ask for the missing frames (or confirm the cut)";
        } else if (c == "timecode") {
            i.fix = "check the edit: a break in timecode usually means dropped or repeated source frames";
        } else if (c == "channels") {
            i.fix = "check the render: this frame has different channels";
        } else if (c == "black") {
            i.fix = "left: a run of black frames looks deliberate (a fade or a gap in the edit)";
        } else {
            i.fix = "check by hand";
        }
    }

    // The comp.
    json nodes = json::array();
    int y = 0;
    std::string prev;
    auto add = [&](const std::string& name, const std::string& type, json params, std::vector<std::string> inputs = {}) {
        json n = {{"name", name}, {"type", type}, {"params", params}, {"ui", {{"x", 0}, {"y", y}}}};
        if (inputs.empty() && !prev.empty()) inputs = {prev};
        if (!inputs.empty()) n["inputs"] = inputs;
        nodes.push_back(n);
        y += 100;
        prev = name;
    };
    if (o.sourceNode.empty())
        add("Read_plate", "Read",
            {{"file", o.platePattern}, {"first", first}, {"last", last}, {"origfirst", first}, {"origlast", last},
             {"missing_frames", "nearest frame"}});
    else
        prev = o.sourceNode;
    if (anyFormat) add("Fix_format", "Reformat", {{"type", "to format"}, {"format", json::array({W, H})}, {"resize", "fit"}});
    if (anyNan) {
        // NaNKiller alone fills a pixel from its neighbours, which fails inside an area of bad pixels
        // (they're all bad): it only makes the values safe; Inpaint fills the area it marks.
        const std::string main = prev;
        const json bad = {{"fix_nan", true}, {"fix_inf", true}, {"fix_negative", anyNeg}};
        json mask = bad;
        mask["output"] = "bad pixels";
        nodes.push_back({{"name", "Bad_value_mask"}, {"type", "NaNKiller"}, {"inputs", {main}}, {"params", mask}, {"ui", {{"x", 200}, {"y", y}}}});
        json fixp = bad;
        fixp["replace_with"] = "neighbours";
        add("Fix_bad_values", "NaNKiller", fixp);
        add("Fill_bad_values", "Inpaint", {{"channels", "rgba"}, {"matte_channel", "A"}, {"search", 64}}, {"Fix_bad_values", "Bad_value_mask"});
    }
    if (maskFrames) {
        const std::string main = prev;
        json mask = {{"name", "Read_pixel_mask"}, {"type", "Read"},
                     {"params", {{"file", maskPattern}, {"first", first}, {"last", last}, {"origfirst", first}, {"origlast", last},
                                 {"missing_frames", "black"}}},
                     {"ui", {{"x", 200}, {"y", y}}}};
        nodes.push_back(mask);
        add("Fix_pixels", "Inpaint", {{"channels", "rgba"}, {"matte_channel", "A"}, {"search", 16}}, {main, "Read_pixel_mask"});
    }
    if (!rebuild.empty() && !good.empty()) {
        const std::string main = prev;
        std::vector<std::pair<long, double>> lookup, src, which;
        for (size_t i = 0; i < good.size(); ++i) lookup.push_back({first + (long)i, (double)good[i]});
        for (long f : rebuild) {
            auto after = std::upper_bound(good.begin(), good.end(), f);
            double idx;
            if (after == good.begin()) idx = 0;                               // hold the first good frame
            else if (after == good.end()) idx = (double)good.size() - 1;      // hold the last
            else {
                const long a = *(after - 1), b = *after;
                idx = (double)(after - 1 - good.begin()) + double(f - a) / double(b - a);
            }
            src.push_back({f, first + idx});
        }
        for (long f = first; f <= last; ++f) which.push_back({f, rebuild.count(f) ? 1.0 : 0.0});
        const int x0 = 200;
        nodes.push_back({{"name", "Good_frames"}, {"type", "TimeWarp"}, {"inputs", {main}},
                         {"params", {{"lookup", keys(lookup, "constant")}, {"filter", "none"}}}, {"ui", {{"x", x0}, {"y", y}}}});
        nodes.push_back({{"name", "Rebuilt_frames"}, {"type", o.interpolator}, {"inputs", {"Good_frames"}},
                         {"params", {{"method", "motion"}, {"timing", "frame"}, {"frame", keys(src, "linear")},
                                     {"input_first", first}, {"input_last", first + (long)good.size() - 1}}},
                         {"ui", {{"x", x0}, {"y", y + 50}}}});
        // Interpolating averages two frames' grain away: put back what the shot has (the intensity
        // is calibrated by `welder qc --fix`: calibrateRegrain in the CLI).
        nodes.push_back({{"name", "Regrain"}, {"type", "Grain"}, {"inputs", {"Rebuilt_frames"}},
                         {"params", {{"size", json::array({1.5, 1.5, 1.5})}, {"irregularity", json::array({0.6, 0.6, 0.6})},
                                     {"intensity", json::array({0, 0, 0})}, {"static", false}}},
                         {"ui", {{"x", x0}, {"y", y + 75}}}});
        add("Fix_frames", "Switch", {{"which", keys(which, "constant")}}, {main, "Regrain"});
        r.rebuilt.assign(rebuild.begin(), rebuild.end());
    }
    if (anyFlicker) {
        std::vector<std::pair<long, double>> amount;
        for (long f = first; f <= last; ++f) amount.push_back({f, flickerFrames.count(f) ? 1.0 : 0.0});
        add("Fix_flicker", "Deflicker", {{"mode", "global"}, {"frames", 3}, {"amount", keys(amount, "constant")}});
    }
    const std::string output = prev;
    if (o.sourceNode.empty()) {
        // Write produces float EXRs, including when the plate came from another format.
        fs::path plateName = fs::path(o.platePattern).filename();
        plateName.replace_extension(".exr");
        r.repairedPattern = (fs::path(o.dir) / plateName).string();
        add("Write_repaired", "Write",
            {{"file", r.repairedPattern}, {"file_type", "exr"}, {"datatype", "float"}, {"compression", "zip"}, {"create_directories", true}});
        r.repairComp = (fs::path(o.dir) / "repair.weld").string();
    }

    return {{"strata", 1}, {"format", {{"width", W}, {"height", H}}}, {"frame_range", json::array({first, last})}, {"nodes", nodes},
            {"output", output}};
}

double calibrateRegrain(Engine& e, Node* g, const Report& report, const Options& o) {
    if (report.rebuilt.empty() || !g) return 0;
    std::vector<double> noise;
    for (auto& f : report.frames)
        if (f.ok && !std::binary_search(report.rebuilt.begin(), report.rebuilt.end(), f.frame)) noise.push_back(f.noise);
    if (noise.empty()) return 0;
    std::sort(noise.begin(), noise.end());
    const double target = noise[noise.size() / 2];
    const double f = (double)report.rebuilt.front();
    auto measure = [&](double amount) {
        g->params.data["intensity"] = json::array({amount, amount, amount});
        g->paramsChanged();
        e.clearMemo();
        const Format fmt = g->format(e, f);
        return analyzeFrame(*e.renderRegion(g, f, fmt.box()), fmt, o).noise;
    };
    const double base = measure(0);
    double amount = 0;
    if (target > base * 1.02) {
        auto solve = [&](double test, double measured) {
            const double k = std::sqrt(std::max(measured * measured - base * base, 1e-12)) / test;
            return std::clamp(std::sqrt(target * target - base * base) / k, 0.0, 1.0);
        };
        amount = solve(0.05, measure(0.05));
        if (amount > 0) amount = solve(amount, measure(amount));
    }
    g->params.data["intensity"] = json::array({amount, amount, amount});
    g->paramsChanged();
    e.clearMemo();
    return amount;
}

void markAfter(Report& r, const Report& after) {
    for (auto& i : r.issues) {
        bool still = false;
        for (auto& a : after.issues) {
            if (a.check != i.check || a.allFrames != i.allFrames) continue;
            if (!i.allFrames && a.frame != i.frame) continue;
            if (i.x >= 0 && (a.x != i.x || a.y != i.y)) continue;
            still = true;
            break;
        }
        i.after = still ? "remaining" : "fixed";
    }
}

}  // namespace strata::qc
