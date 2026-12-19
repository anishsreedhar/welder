// QC tests (io/QC.h): a synthetic grainy plate, clean and with planted defects, through
// analyzeFrame + buildReport. Every planted defect must be found, and the clean plate must pass
// without warnings.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <exception>
#include <functional>
#include <limits>
#include <string>

#include "core/Comp.h"
#include "core/Engine.h"
#include "io/QC.h"
#include "io/QCRepair.h"
#ifdef _MSC_VER
#include <crtdbg.h>
#endif

using namespace strata;

static int g_failed = 0, g_checks = 0;
#define CHECK(c)                                                                     \
    do {                                                                             \
        ++g_checks;                                                                  \
        if (!(c)) { ++g_failed; std::printf("  FAIL line %d: %s\n", __LINE__, #c); } \
    } while (0)

namespace {

constexpr int W = 256, H = 144;

float grain(int x, int y, long frame, float amount) {
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)frame * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    h ^= h >> 15;
    return amount * ((float)(h & 0xffff) / 65535.0f - 0.5f);
}

// A soft gradient with a few shapes, fresh grain every frame.
Image plate(long frame, float grainAmount = 0.02f, float gain = 1.0f) {
    Image img(Box(0, 0, W, H), rgbaChannels());
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            float* p = img.px(x, y);
            float v = 0.15f + 0.35f * (float)x / W + 0.1f * (float)y / H;
            if ((x / 30 + y / 30) % 2 == 0) v += 0.08f;           // some detail, so sharpness has something to see
            if (std::hypot(x - 180.0, y - 80.0) < 25) v = 0.7f;   // a bright disc
            v = (v + grain(x, y, frame, grainAmount)) * gain;
            p[0] = v * 1.02f, p[1] = v, p[2] = v * 0.95f, p[3] = 1;
        }
    return img;
}

Image boxBlur(const Image& in, int r) {
    Image out(in.bounds, in.channels);
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            for (int c = 0; c < in.nch(); ++c) {
                double s = 0;
                int n = 0;
                for (int dy = -r; dy <= r; ++dy)
                    for (int dx = -r; dx <= r; ++dx) {
                        const int xx = std::clamp(x + dx, 0, W - 1), yy = std::clamp(y + dy, 0, H - 1);
                        s += in.px(xx, yy)[c], ++n;
                    }
                out.px(x, y)[c] = (float)(s / n);
            }
    return out;
}

bool has(const qc::Report& r, const std::string& check, long frame = -1) {
    for (auto& i : r.issues)
        if (i.check == check && (frame < 0 || (!i.allFrames && i.frame == frame))) return true;
    return false;
}

qc::Report run(const std::function<Image(long)>& make, long first, long last, const std::function<bool(long)>& missing = {}) {
    std::vector<qc::FrameStats> frames;
    Format fmt;
    fmt.width = W;
    fmt.height = H;
    for (long f = first; f <= last; ++f) {
        qc::FrameStats s;
        if (missing && missing(f)) {
            s.frame = f;
            s.ok = false;
            s.error = "missing file";
        } else {
            s = qc::analyzeFrame(make(f), fmt);
            s.frame = f;
        }
        frames.push_back(s);
    }
    return qc::buildReport(frames, "synthetic");
}

void printIssues(const qc::Report& r) {
    for (auto& i : r.issues)
        std::printf("    %s %s %s\n", i.allFrames ? "all" : std::to_string(i.frame).c_str(), i.check.c_str(), i.message.c_str());
}

}  // namespace

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);  // keep every line when a failure aborts the run
    std::set_terminate([] {  // say which exception ended the run
        try {
            if (auto e = std::current_exception()) std::rethrow_exception(e);
            std::fprintf(stderr, "terminate called without an exception\n");
        } catch (const std::exception& e) {
            std::fprintf(stderr, "uncaught exception: %s\n", e.what());
        } catch (...) {
            std::fprintf(stderr, "uncaught non-standard exception\n");
        }
        std::abort();
    });
#ifdef _MSC_VER
    // A Debug CRT assertion goes to stderr instead of a dialog nobody sees in CI.
    for (int k : {_CRT_WARN, _CRT_ERROR, _CRT_ASSERT}) {
        _CrtSetReportMode(k, _CRTDBG_MODE_FILE);
        _CrtSetReportFile(k, _CRTDBG_FILE_STDERR);
    }
#endif
    std::printf("clean plate\n");
    {
        qc::Report r = run([](long f) { return plate(f); }, 1001, 1012);
        printIssues(r);
        CHECK(r.pass());
        CHECK(r.warnings == 0);
        CHECK(r.frames.size() == 12);
        CHECK(r.frames[0].sharpness > 0);
        CHECK(r.frames[0].noise > 0);
    }

    std::printf("planted defects\n");
    {
        auto make = [](long f) -> Image {
            Image img = f == 1006 ? plate(1005) : f == 1004 ? plate(f, 0.02f, 1.12f) : f == 1011 ? plate(f, 0.09f) : plate(f);
            if (f == 1009) img = boxBlur(img, 2);
            img.px(100, 50)[0] = img.px(100, 50)[1] = img.px(100, 50)[2] = 8.0f;  // stuck hot pixel, every frame
            if (f == 1008) {
                img.px(10, 10)[1] = std::numeric_limits<float>::quiet_NaN();
                img.px(20, 20)[0] = std::numeric_limits<float>::infinity();
            }
            if (f == 1010) img.px(30, 30)[0] = img.px(30, 30)[1] = img.px(30, 30)[2] = 25.0f;  // a firefly
            return img;
        };
        qc::Report r = run(make, 1001, 1012, [](long f) { return f == 1007; });
        printIssues(r);
        CHECK(!r.pass());
        CHECK(has(r, "missing", 1007));
        CHECK(has(r, "flicker", 1004));
        CHECK(has(r, "duplicate", 1006));
        CHECK(has(r, "nan", 1008));
        CHECK(has(r, "inf", 1008));
        CHECK(has(r, "soft", 1009));
        CHECK(has(r, "hot_pixel", 1010));
        CHECK(has(r, "noise", 1011));
        CHECK(has(r, "stuck_pixel"));
        CHECK(!has(r, "hot_pixel", 1002));  // the stuck pixel is reported once, not on every frame
        CHECK(!has(r, "flicker", 1003));
        CHECK(!has(r, "soft", 1008));
    }

    std::printf("a fade is not flicker\n");
    {
        qc::Report r = run([](long f) { return plate(f, 0.02f, 1.0f - 0.06f * (float)(f - 1001)); }, 1001, 1010);
        printIssues(r);
        CHECK(!has(r, "flicker"));
    }

    std::printf("compression blocking\n");
    {
        Format fmt;
        fmt.width = W;
        fmt.height = H;
        Image smooth = plate(1, 0.0f);
        Image blocky(smooth.bounds, smooth.channels);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x) {
                // each 8x8 block (from the top-left, as codecs lay them out) flattened to its corner value
                const int fy = H - 1 - y, bx = x / 8 * 8, by = H - 1 - fy / 8 * 8;
                for (int c = 0; c < 4; ++c) blocky.px(x, y)[c] = smooth.px(bx, by)[c];
            }
        CHECK(qc::analyzeFrame(smooth, fmt).blockiness < 1.35);
        CHECK(qc::analyzeFrame(blocky, fmt).blockiness > 1.35);
    }

    std::printf("clipping, negatives, black\n");
    {
        Format fmt;
        fmt.width = W;
        fmt.height = H;
        Image img = plate(1);
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                for (int c = 0; c < 3; ++c) img.px(x, y)[c] = std::min(img.px(x, y)[c], 0.5f);  // a hard ceiling
        img.px(5, 5)[2] = -0.2f;
        qc::Report r = qc::buildReport({qc::analyzeFrame(img, fmt)}, "one");
        printIssues(r);
        CHECK(has(r, "clipped"));
        CHECK(has(r, "negative"));
        CHECK(r.frames[0].negative == 1);
        Image black(Box(0, 0, W, H), rgbaChannels());
        CHECK(has(qc::buildReport({qc::analyzeFrame(black, fmt)}, "black"), "black"));
    }

    std::printf("report output\n");
    {
        qc::Report r = run([](long f) { return plate(f); }, 1, 4);
        const json j = r.toJson();
        CHECK(j["pass"].get<bool>());
        CHECK(j["frames"].size() == 4);
        const std::string html = r.toHtml();
        CHECK(html.find("<svg") != std::string::npos);
        CHECK(html.find("PASS") != std::string::npos);
    }

    std::printf("Grain adds texture, not a brightness shift\n");
    {
        registerBuiltinNodes();
        json j = {{"strata", 1}, {"format", {{"width", 256}, {"height", 144}}}, {"frame_range", {1, 1}},
                  {"nodes", json::array({{{"name", "C"}, {"type", "Constant"}, {"params", {{"format", {256, 144}}, {"color", {0.5, 0.5, 0.5, 1}}}}},
                                         {{"name", "G"}, {"type", "Grain"}, {"inputs", {"C"}},
                                          {"params", {{"intensity", {0.1, 0.1, 0.1}}, {"size", {1.5, 1.5, 1.5}}}}}})}};
        auto comp = Comp::fromJson(j, ".");
        Engine e;
        Node* g = comp->find("G");
        ImagePtr img = e.renderRegion(g, 1, Box(0, 0, 256, 144));
        double sum = 0, sq = 0;
        const int gi = img->ch("G");
        for (int y = 0; y < 144; ++y)
            for (int x = 0; x < 256; ++x) { const double v = img->px(x, y)[gi]; sum += v, sq += v * v; }
        const double n = 256.0 * 144, mean = sum / n, sd = std::sqrt(sq / n - mean * mean);
        std::printf("    mean %.4f  sd %.4f\n", mean, sd);
        CHECK(std::fabs(mean - 0.5) < 0.005);  // was 0.4: the grain averaged -1 x intensity
        CHECK(sd > 0.02);
    }

    std::printf("repair plan\n");
    {
        auto make = [](long f) -> Image {
            Image img = f == 1006 ? plate(1005) : f == 1004 ? plate(f, 0.02f, 1.12f) : plate(f);
            img.px(100, 50)[0] = img.px(100, 50)[1] = img.px(100, 50)[2] = 8.0f;
            if (f == 1008) img.px(10, 10)[1] = std::numeric_limits<float>::quiet_NaN();
            return img;
        };
        qc::Report r = run(make, 1001, 1010, [](long f) { return f == 1007; });
        qc::RepairOptions ro;
        ro.platePattern = "/plates/shot.####.exr";
        ro.dir = (std::filesystem::temp_directory_path() / "welder_qc_repair_test").string();
        const json comp = qc::planRepair(r, ro);
        std::set<std::string> types;
        for (auto& n : comp["nodes"]) types.insert(n["type"].get<std::string>());
        for (const char* t : {"Read", "NaNKiller", "Inpaint", "TimeWarp", "OFlow", "Grain", "Switch", "Deflicker", "Write"}) CHECK(types.count(t));
        CHECK(r.rebuilt == std::vector<long>({1006, 1007}));
        for (auto& i : r.issues) CHECK(i.fixable);
        CHECK(r.repairedPattern.find("welder_qc_repair_test") != std::string::npos);
        ro.platePattern = "/plates/shot.####.dpx";
        const auto retry = qc::planRepair(r, ro);
        auto maskFile = [](const json& plan) {
            for (const auto& node : plan.at("nodes"))
                if (node.at("name") == "Read_pixel_mask") return node.at("params").at("file").get<std::string>();
            return std::string{};
        };
        CHECK(!maskFile(retry).empty() && maskFile(retry) != maskFile(comp));
        CHECK(std::filesystem::path(r.repairedPattern).filename() == "shot.####.exr");
        // The editor uses the artist's existing Read, whose default is to fail on missing frames.
        // Frame 2 is absent. Both the TimeWarp and the Switch must ask for frame 3 instead.
        const auto folder = std::filesystem::path(ro.dir);
        {  // a 2x1 uncompressed TGA: a format every build reads natively (.ppm needs OpenImageIO)
            const unsigned char tga[] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 1, 0, 24, 0x20, 'a', 'b', 'c', 'd', 'e', 'f'};
            std::ofstream(folder / "plate.0003.tga", std::ios::binary).write(reinterpret_cast<const char*>(tga), sizeof tga);
        }
        const json nodes = json::array({
            {{"name", "Plate"}, {"type", "Read"}, {"params", {{"file", (folder / "plate.####.tga").string()},
                {"first", 1}, {"last", 3}, {"origfirst", 1}, {"origlast", 3}}}},
            {{"name", "Good"}, {"type", "TimeWarp"}, {"inputs", {"Plate"}}, {"params", {{"lookup", 3}}}},
            {{"name", "Fixed"}, {"type", "Switch"}, {"inputs", {"Plate", "Good"}}, {"params", {{"which", 1}}}}
        });
        auto shot = Comp::fromJson({{"strata", 1}, {"nodes", nodes}}, ".");
        Engine engine;
        auto* fixed = shot->find("Fixed");
        CHECK(fixed->format(engine, 2).width == 2);
        CHECK(!engine.channels(fixed, 2).empty());
        CHECK(!engine.dod(fixed, 2).empty());
        std::filesystem::remove_all(ro.dir);
    }

    std::printf("colour space, frame rate, range, timecode\n");
    {
        Format fmt;
        fmt.width = W;
        fmt.height = H;
        const json acescg = {0.713, 0.293, 0.165, 0.830, 0.128, 0.044, 0.32168, 0.33767};
        const json rec709 = {0.64, 0.33, 0.30, 0.60, 0.15, 0.06, 0.3127, 0.3290};
        std::vector<qc::FrameStats> frames;
        for (long f = 1003; f <= 1012; ++f) {
            qc::FrameStats st = qc::analyzeFrame(plate(f), fmt);
            st.frame = f;
            const long tcf = (f - 1001) + (f >= 1009 ? 3 : 0);  // a jump of 3 at 1009
            char tc[32];
            std::snprintf(tc, sizeof tc, "01:00:%02ld:%02ld", tcf / 24, tcf % 24);
            json md = {{"exr/chromaticities", f == 1006 ? rec709 : acescg}, {"fps", f == 1007 ? 25.0 : 24.0}, {"timecode", tc}};
            qc::applyMetadata(st, md);
            frames.push_back(st);
        }
        CHECK(frames[0].colorspace == "ACEScg");
        CHECK(frames[3].colorspace == "Rec.709");
        qc::Options o;
        o.expectColorspace = "ACEScg";
        o.expectFps = 24;
        o.expectFirst = 1001;
        o.expectLast = 1012;
        qc::Report r = qc::buildReport(frames, "meta", o);
        printIssues(r);
        CHECK(has(r, "colorspace", 1006));
        CHECK(has(r, "fps", 1007));
        CHECK(has(r, "timecode", 1009));
        CHECK(!has(r, "timecode", 1008));
        CHECK(has(r, "range"));
        o.expectColorspace = "lin_ap1";  // another name for ACEScg
        {
            bool whole = false;
            for (auto& i : qc::buildReport(frames, "meta", o).issues) whole = whole || (i.check == "colorspace" && i.allFrames);
            CHECK(!whole);  // lin_ap1 is ACEScg: no whole-shot mismatch
        }
        o.expectColorspace = "Rec.2020";
        bool whole = false;
        for (auto& i : qc::buildReport(frames, "meta", o).issues) whole = whole || (i.check == "colorspace" && i.allFrames);
        CHECK(whole);
        // a tag instead of primaries, and the ACES container flag
        qc::FrameStats t;
        qc::applyMetadata(t, {{"exr/oiio:ColorSpace", "ACES - ACEScg"}});
        CHECK(t.colorspace == "ACES - ACEScg");
        qc::FrameStats a;
        qc::applyMetadata(a, {{"exr/acesImageContainerFlag", 1}});
        CHECK(a.colorspace == "ACES2065-1");
    }

    std::printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
