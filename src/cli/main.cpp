// strata — command-line renderer.
//
//   welder render <comp.weld> [-f 1-100] [-w Write1,Write2] [-t threads] [--cache-mb N] [-v]
//   welder node   <comp.weld> <NodeName> -o out.exr [-f frame]
//   welder info   <comp.weld>
//   welder nk     <comp.weld> [-o shot.nk]       (a .nk script)
//   welder python <script.py> [--comp shot.weld] [--python exe] [script args...] [-- more script args]
//   welder mcp    [--headless] [--comp shot.weld] [--http port]   (an MCP server: core/Mcp.h)
//   welder compare <test> <reference> [-f frames] [--tolerance t] [--fail-percent p] [--diff d.####.exr] [--json r.json]
//   welder qc <plate.####.exr> | --comp <comp.weld> --node <Node>  [-f frames] [--html r.html] [--json r.json]
//   strata types
//   strata ofx-list [plugin paths...]
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "gpu/Gpu.h"
#include "../core/Brand.h"
#include "../core/Update.h"
#include "../core/Comp.h"
#include "../core/Platform.h"
#include "../core/NetPath.h"
#include "../core/Engine.h"
#include "../core/FrameList.h"
#include "../core/Mcp.h"
#include "../core/NkExport.h"
#include "../core/ScriptApi.h"
#include "../io/Compare.h"
#include "../io/ImageIO.h"
#include "../io/QC.h"
#include "../io/QCRepair.h"
#include "../ofx/OfxHost.h"

using namespace strata;

namespace strata::stress { int run(int argc, char** argv, int start); }

namespace {

void usage() {
    std::cerr << "welder " STRATA_VERSION " — open-source node-based compositor (headless)\n\n"
                 "usage:\n"
                 "  welder render <comp.weld> [-f 1-100|1-100x2|1,5,9] [-w Write1,..] [-t threads] [--cache-mb N] [--scale 0.5] [-c] [-v] [--no-gpu] [--allow-write-python] [--path-mappings mappings.json]\n"
                 "  welder node   <comp.weld> <NodeName> -o out.(exr|dpx|tif|png|jpg) [-f frame]\n"
                 "  welder info   <comp.weld>\n"
                 "  welder nk     <comp.weld> [-o shot.nk]   (export to a .nk script)\n"
                 "  welder bench  <comp.weld> <Node> [EditedNode] [-f frame]\n"
                 "  welder gpu-bench [4096x2160] [-t threads]   (everyday nodes: CPU vs GPU)\n"
                 "  welder stress [--size 4096x2160] [--layers 6] [--frames 10] [--minutes N] [--plates seq.####.exr]   (stability test)\n"
                 "  welder python <script.py> [--comp shot.weld] [--python exe] [script args...]\n"
                 "  welder mcp    [--headless] [--comp shot.weld] [--http port]   (MCP server for AI clients, docs/MCP.md)\n"
                 "  welder compare <test> <reference> [-f 1001-1100] [--tolerance 0.002] [--fail-percent 0] [--channels R,G,B,A]\n"
                 "                 [--diff diff.####.exr] [--json report.json] [-q]   (image / sequence regression check: docs/NK_COMPARE.md)\n"
                 "  welder qc     <plate.####.exr> [-f 1001-1100] [--html report.html] [--json report.json] [-q]\n"
                 "  welder qc     --comp <comp.weld> --node <Node> [-f 1001-1100] [...]   (plate / render QC: docs/QC.md)\n"
                 "                 [--flicker 3] [--soft 30] [--noise 40] [--blocking 1.35] [--clip 0.5] [--outlier 4] [--negatives-are-errors]\n"
                 "                 [--fix [--render] [--fix-dir dir] [--rife] [--no-fix flicker,hot_pixel,...] [--fix-negatives]]   (repair comp)\n"
                 "  welder types\n"
                 "  welder ofx-list [dir ...]   (also searches $OFX_PLUGIN_PATH)\n";
}

bool parseRange(const std::string& s, double& a, double& b) {
    auto dash = s.find('-', 1);
    try {
        if (dash == std::string::npos) {
            a = b = std::stod(s);
        } else {
            a = std::stod(s.substr(0, dash));
            b = std::stod(s.substr(dash + 1));
        }
    } catch (...) {
        return false;
    }
    return b >= a;
}

std::vector<std::string> split(const std::string& s, char sep) {
    std::vector<std::string> r;
    std::stringstream ss(s);
    std::string it;
    while (std::getline(ss, it, sep))
        if (!it.empty()) r.push_back(it);
    return r;
}

struct Args {
    std::vector<std::string> pos;
    std::string frames, writes, out, pathMappings;
    int threads = 0;
    long cacheMb = 0;  // 0: from the machine's RAM (platform::renderCacheMB)
    bool verbose = false;
    bool allowWritePython = false;
    bool continueOnError = false;  // render: log a failed frame and go on
    double scale = 1.0;            // render: proxy scale
};

Args parseArgs(int argc, char** argv, int start) {
    Args a;
    for (int i = start; i < argc; ++i) {
        std::string s = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + s);
            return argv[++i];
        };
        if (s == "-f" || s == "--frames") a.frames = next();
        else if (s == "-w" || s == "--write") a.writes = next();
        else if (s == "-o" || s == "--output") a.out = next();
        else if (s == "-t" || s == "--threads") a.threads = std::stoi(next());
        else if (s == "--cache-mb") a.cacheMb = std::stol(next());
        else if (s == "-v" || s == "--verbose") a.verbose = true;
        else if (s == "-c" || s == "--continue") a.continueOnError = true;
        else if (s == "--scale") a.scale = std::stod(next());
        else if (s == "--path-mappings") a.pathMappings = next();
        else if (s == "--allow-write-python") a.allowWritePython = true;
        else if (s == "--no-gpu") gpu::setEnabled(false);
        else a.pos.push_back(s);
    }
    return a;
}

EngineOptions engineOpts(const Args& a) {
    EngineOptions o;
    o.threads = a.threads;
    o.finalRender = true;  // Precomps read their network copies
    o.cacheBytes = (size_t)(a.cacheMb > 0 ? std::max(16L, a.cacheMb) : platform::renderCacheMB()) << 20;
    return o;
}

std::unique_ptr<Comp> load(const std::string& path) {
    auto comp = Comp::loadFile(path);
    for (auto& w : comp->warnings) std::cerr << "warning: " << w << "\n";
    return comp;
}

int cmdRender(const Args& a) {
    if (a.pos.empty()) { usage(); return 2; }
    auto comp = load(a.pos[0]);
    std::vector<double> frames;
    if (a.frames.empty()) {
        for (double f = comp->firstFrame; f <= comp->lastFrame; f += 1.0) frames.push_back(f);
    } else {
        std::string err;
        if (!parseFrameList(a.frames, frames, &err)) {
            std::cerr << "bad frame range: " << a.frames << " (" << err << ")\n";
            return 2;
        }
    }
    std::vector<Node*> writes;
    if (!a.writes.empty()) {
        for (auto& n : split(a.writes, ',')) {
            Node* w = comp->find(n);
            if (!w || !w->isExecutable()) { std::cerr << "no enabled Write node named " << n << "\n"; return 2; }
            writes.push_back(w);
        }
    } else {
        for (auto& n : comp->nodes)
            if (n->isExecutable() && n->rendersWithWrites()) writes.push_back(n.get());
    }
    if (writes.empty()) { std::cerr << "nothing to render: no Write nodes\n"; return 2; }

    auto options = engineOpts(a);
    options.allowWritePython = a.allowWritePython;
    Engine engine(options);
    if (a.scale > 0 && a.scale < 1) engine.setScale(a.scale);
    auto t0 = std::chrono::steady_clock::now();
    for (Node* w : writes) w->beginExecute(engine, frames.front(), frames.back());
    int failed = 0;
    try {
        for (double f : frames) {
            for (Node* w : writes) {
                auto ts = std::chrono::steady_clock::now();
                try {
                    try {
                        w->execute(engine, f);
                    } catch (const std::bad_alloc&) {
                        // out of memory: drop the caches, keep half the tile cache, and render the frame again
                        const size_t now = engine.cacheStats().budget;
                        engine.cache().clear();
                        engine.clearAssembled();
                        engine.setCacheBudget(std::max(size_t(512) << 20, now / 2));
                        for (auto& n : comp->nodes)
                            if (n->type == "Read") n->paramsChanged();
                        std::printf("frame %g: ran short of memory - freed the caches, rendering it again\n", f);
                        std::fflush(stdout);
                        w->execute(engine, f);
                    }
                } catch (const std::exception& e) {
                    if (!a.continueOnError) throw;
                    ++failed;
                    // one line per failure: the editor's frame server reads these
                    std::printf("error frame %g  %s: %s\n", f, w->name.c_str(), e.what());
                    std::fflush(stdout);
                    continue;
                }
                double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - ts).count();
                std::printf("frame %g  %s  %.1f ms\n", f, w->name.c_str(), ms);
                std::fflush(stdout);
            }
        }
    } catch (...) {
        for (Node* w : writes) {
            try { w->finishExecute(false); } catch (...) {}
        }
        throw;
    }
    for (Node* w : writes) w->finishExecute(true);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    auto st = engine.cacheStats();
    std::printf("done: %d frame(s) in %.2fs, %d thread(s)%s\n", (int)frames.size(), secs, engine.threads(),
                failed ? (", " + std::to_string(failed) + " failed").c_str() : "");
    if (a.verbose)
        std::printf("cache: %.1f / %.1f MB, %zu tiles, %llu hits, %llu misses, %llu evictions\n", st.bytes / 1048576.0,
                    st.budget / 1048576.0, st.entries, (unsigned long long)st.hits, (unsigned long long)st.misses,
                    (unsigned long long)st.evictions);
    return failed ? 3 : 0;
}

int cmdNode(const Args& a) {
    if (a.pos.size() < 2 || a.out.empty()) { usage(); return 2; }
    auto comp = load(a.pos[0]);
    Node* n = comp->find(a.pos[1]);
    if (!n) { std::cerr << "no node named " << a.pos[1] << "\n"; return 2; }
    double f = comp->firstFrame, dummy;
    if (!a.frames.empty()) parseRange(a.frames, f, dummy);
    Engine engine(engineOpts(a));
    Format fmt = n->format(engine, f);
    ImagePtr img = engine.renderRegion(n, f, fmt.box());
    writeImage(a.out, *img, fmt, WriteOptions{ExrPixelType::Float});
    std::printf("wrote %s (%dx%d, %zu channels) from %s @ %g\n", a.out.c_str(), fmt.width, fmt.height,
                img->channels.size(), n->name.c_str(), f);
    return 0;
}

// Timing: cold render (empty cache) and warm re-render after touching one node,
// at full resolution and at proxy scales. Shows where interactive time goes.
int cmdBench(const Args& a) {
    if (a.pos.size() < 2) { usage(); return 2; }
    auto comp = load(a.pos[0]);
    Node* n = comp->find(a.pos[1]);
    if (!n) { std::cerr << "no node named " << a.pos[1] << "\n"; return 2; }
    Node* touch = a.pos.size() > 2 ? comp->find(a.pos[2]) : nullptr;
    double f = comp->firstFrame, dummy;
    if (!a.frames.empty()) parseRange(a.frames, f, dummy);
    std::printf("%-8s %10s %10s %10s\n", "scale", "cold ms", "warm ms", "edit ms");
    for (double sc : {1.0, 0.5, 0.25}) {
        Engine e(engineOpts(a));
        e.setScale(sc);
        auto time = [&](auto fn) {
            auto t0 = std::chrono::steady_clock::now();
            fn();
            return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        };
        Box box = n->format(e, f).box();
        double cold = time([&] { e.renderRegion(n, f, box); });
        double warm = time([&] { e.renderRegion(n, f, box); });
        double edit = 0;
        if (touch) {
            touch->params.data["__bench"] = 1;  // changes its hash, like a knob edit
            touch->paramsChanged();
            e.clearMemo();
            edit = time([&] { e.renderRegion(n, f, box); });
            touch->params.data.erase("__bench");
            e.clearMemo();
        }
        std::printf("%-8g %10.1f %10.1f %10.1f\n", sc, cold, warm, edit);
    }
    return 0;
}

// gpu-bench: everyday nodes on a synthetic plate, on the CPU, forced onto the GPU, and as the
// router chooses (Gpu.h), so the GPU paths can be measured on a real card. The source is
// rendered once and cached; each timing re-renders only the node being measured.
int cmdGpuBench(const Args& a) {
    int W = 4096, H = 2160;
    if (!a.pos.empty() && std::sscanf(a.pos[0].c_str(), "%dx%d", &W, &H) != 2) { usage(); return 2; }
    std::printf("GPU: %s\n%dx%d, RGBA float, tiles of %d, %d threads\n", gpu::status().c_str(), W, H, engineOpts(a).tileSize,
                a.threads > 0 ? a.threads : (int)std::thread::hardware_concurrency());
    json tx = json::object();
    tx["keys"] = json::array({json::array({1, 0}), json::array({2, 60})});
    json nodes = json::array({
        {{"name", "Plate"}, {"type", "Noise"}, {"params", {{"size", 40}}}},
        {{"name", "Src"}, {"type", "Grade"}, {"inputs", {"Plate"}}, {"params", {{"multiply", {1.4, 1.1, 0.9, 1}}, {"channels", "rgba"}}}},
        {{"name", "Fg"}, {"type", "Transform"}, {"inputs", {"Src"}}, {"params", {{"translate", {37, -21}}, {"filter", "impulse"}}}},
    });
    struct Case {
        const char* label;
        const char* type;
        json params;
        bool twoInputs = false;
    };
    const std::vector<Case> cases = {
        {"Grade (multiply, offset)", "Grade", {{"multiply", 1.3}, {"offset", 0.02}}},
        {"Grade (with gamma)", "Grade", {{"gamma", {0.8, 1.2, 1.5, 1}}, {"multiply", 1.2}}},
        {"ColorCorrect (ranges)", "ColorCorrect", {{"contrast", 1.2}, {"gamma", 0.9}, {"shadows.gain", 1.1}, {"highlights.saturation", 0.7}}},
        {"Saturation", "Saturation", {{"saturation", 1.4}}},
        {"Gamma", "Gamma", {{"value", 2.2}}},
        {"Merge over", "Merge", {{"operation", "over"}}, true},
        {"Merge screen (video colorspace)", "Merge", {{"operation", "screen"}, {"video_colorspace", true}}, true},
        {"Transform (rotate, cubic)", "Transform", {{"rotate", 7.5}, {"scale", 1.1}}},
        {"Transform (motion blur)", "Transform", {{"translate", json::array({tx, 0})}, {"rotate", 3}, {"motionblur", 1}}},
        {"Blur (size 20)", "Blur", {{"size", 20}}},
    };
    for (size_t i = 0; i < cases.size(); ++i) {
        json in = cases[i].twoInputs ? json::array({"Src", "Fg"}) : json::array({"Src"});
        nodes.push_back({{"name", "N" + std::to_string(i)}, {"type", cases[i].type}, {"inputs", in}, {"params", cases[i].params}});
    }
    json j = {{"strata", 1}, {"format", {{"width", W}, {"height", H}}}, {"frame_range", {1, 10}}, {"nodes", nodes}};
    auto comp = Comp::fromJson(j, std::filesystem::current_path());
    Engine e(engineOpts(a));
    const double f = 1.5;
    Box box(0, 0, W, H);
    e.renderRegion(comp->find("Src"), f, box);
    e.renderRegion(comp->find("Fg"), f, box);
    const bool hadGpu = gpu::available();
    int edit = 0;
    auto timeNode = [&](Node* n) {  // a fresh render of n alone (its inputs are cached)
        n->params.data["__bench"] = ++edit;
        n->paramsChanged();
        e.clearMemo();
        auto t0 = std::chrono::steady_clock::now();
        e.renderRegion(n, f, box);
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    };
    auto best = [&](Node* n, int runs) {
        double b = 1e30;
        for (int r = 0; r < runs; ++r) b = std::min(b, timeNode(n));
        return b;
    };
    std::printf("\n%-34s %10s %10s %10s %8s\n", "node", "CPU ms", "GPU ms", "auto ms", "GPU x");
    for (size_t i = 0; i < cases.size(); ++i) {
        Node* n = comp->find("N" + std::to_string(i));
        gpu::setEnabled(false);
        const double cpu = best(n, 3);
        gpu::setEnabled(true);
        double g = 0, au = 0;
        if (hadGpu) {
            gpu::setRoute(gpu::RouteMode::Gpu);
            timeNode(n);  // the first builds the pipeline
            g = best(n, 3);
            gpu::setRoute(gpu::RouteMode::Auto);
            timeNode(n);  // the router learns on the first tiles
            au = best(n, 3);
        }
        if (hadGpu) std::printf("%-34s %10.1f %10.1f %10.1f %7.1fx\n", cases[i].label, cpu, g, au, g > 0 ? cpu / g : 0.0);
        else std::printf("%-34s %10.1f %10s %10s\n", cases[i].label, cpu, "-", "-");
    }
    if (hadGpu) {
        std::printf("\nthe router (one line per kind of job):\n");
        for (auto& l : gpu::routeSummary()) std::printf("  %s\n", l.c_str());
    }
    return 0;
}

int cmdNk(const Args& a) {
    if (a.pos.empty()) { usage(); return 2; }
    // from the file itself: exporting needs no plugins or media
    std::ifstream in(a.pos[0]);
    if (!in) { std::cerr << "cannot open " << a.pos[0] << "\n"; return 1; }
    nk::ExportResult r = nk::exportCompJson(json::parse(in));
    std::string out = a.out;
    if (out.empty()) {
        out = a.pos[0];
        auto dot = out.rfind('.');
        out = (dot == std::string::npos ? out : out.substr(0, dot)) + ".nk";
    }
    std::ofstream f(out, std::ios::binary);
    if (!f) { std::cerr << "cannot write " << out << "\n"; return 1; }
    f << r.text;
    std::printf("%s -> %s: %d nodes, %d without a .nk equivalent (NoOps)\n", a.pos[0].c_str(), out.c_str(), r.nodes, r.placeholders);
    for (auto& w : r.warnings) std::printf("  %s\n", w.c_str());
    return 0;
}

// `welder python`: run a Python script that drives Welder through the welder module
// (tools/python/welder), with no editor. The comp it works on is the one --comp opens, or one
// the script opens or makes itself.
class CliScriptHost : public ScriptHost {
public:
    std::unique_ptr<Comp> c;
    std::unique_ptr<Engine> e;
    Comp* comp() override { return c.get(); }
    void setComp(std::unique_ptr<Comp> n) override {
        e.reset();  // (its caches belong to the old graph)
        c = std::move(n);
        for (auto& w : c->warnings) std::cerr << "warning: " << w << "\n";
    }
    Engine& engine() override {
        if (!e) {
            EngineOptions o;
            o.finalRender = true;
            o.cacheBytes = (size_t)platform::renderCacheMB() << 20;
            e = std::make_unique<Engine>(o);
        }
        return *e;
    }
    void changed(Node*) override { Engine::graphChanged(); }
};

int cmdPython(int argc, char** argv) {
    std::string script, compPath, python;
    std::vector<std::string> args;
    bool rest = false;  // after "--": everything is the script's
    for (int i = 2; i < argc; ++i) {
        std::string s = argv[i];
        if (!rest && s == "--") {
            rest = true;
        } else if (!rest && (s == "--comp" || s == "--python") && i + 1 < argc) {
            (s == "--comp" ? compPath : python) = argv[++i];
        } else if (script.empty()) {
            script = s;
        } else {
            args.push_back(s);  // the script's own arguments
        }
    }
    if (script.empty()) { usage(); return 2; }
    CliScriptHost host;
    if (!compPath.empty()) host.setComp(load(compPath));
    std::string err;
    int code = scripting::runScript(host, script, args, python, &err);
    if (code < 0 && !err.empty()) {
        std::cerr << "error: " << err << "\n";
        return 1;
    }
    return code;
}

// `welder mcp`: an MCP server on stdin / stdout for AI clients. By default it passes tool calls on
// to the editor (its MCP server, Edit > Preferences); --headless (or --comp) works on a comp of
// its own, --http serves that comp over HTTP instead of stdio.
int cmdMcp(int argc, char** argv) {
    std::string compPath;
    bool headless = false;
    int httpPort = -1;
    for (int i = 2; i < argc; ++i) {
        std::string s = argv[i];
        if (s == "--headless") headless = true;
        else if (s == "--comp" && i + 1 < argc) compPath = argv[++i], headless = true;
        else if (s == "--http") httpPort = i + 1 < argc && argv[i + 1][0] != '-' ? std::atoi(argv[++i]) : mcp::kDefaultPort, headless = true;
        else { usage(); return 2; }
    }
    if (!headless) return mcp::runStdio(nullptr);
    CliScriptHost host;
    if (!compPath.empty()) host.setComp(load(compPath));
    else host.newComp(0, 0);  // (an empty comp to start from)
    mcp::DirectRunner runner(host);
    if (httpPort < 0) return mcp::runStdio(&runner);
    mcp::Server server(runner);
    mcp::HttpOptions o;
    o.port = httpPort;
    o.token = mcp::loadToken();
    std::string err;
    auto http = mcp::HttpServer::start(o, [&server](const std::string& b) { return server.handleText(b); }, &err);
    if (!http) {
        std::cerr << "error: " << err << "\n";
        return 1;
    }
    std::cerr << "welder mcp: http://127.0.0.1:" << http->port() << "/mcp\n"
              << "  header: Authorization: Bearer <the token in " << mcp::tokenPath() << ">\n";
    for (;;) std::this_thread::sleep_for(std::chrono::seconds(3600));
}

int cmdInfo(const Args& a) {
    if (a.pos.empty()) { usage(); return 2; }
    auto comp = load(a.pos[0]);
    Engine engine;
    std::printf("format %dx%d  frames %g-%g  fps %g  nodes %zu\n", comp->format.width, comp->format.height,
                comp->firstFrame, comp->lastFrame, comp->fps, comp->nodes.size());
    for (auto& n : comp->nodes) {
        std::string ins;
        for (Node* i : n->inputs) ins += (ins.empty() ? "" : ", ") + (i ? i->name : std::string("-"));
        std::printf("  %-20s %-14s [%s]", n->name.c_str(), n->type.c_str(), ins.c_str());
        try {
            Box b = engine.dod(n.get(), comp->firstFrame);
            std::printf("  bbox %d,%d %d,%d", b.x1, b.y1, b.x2, b.y2);
        } catch (const std::exception& e) {
            std::printf("  (error: %s)", e.what());
        }
        std::printf("\n");
    }
    return 0;
}

// compare: a render against reference frames (tools/nk_compare.py drives it for .nk imports).
// Exit code 0: every frame within tolerance; 1: some differ; 2: a file couldn't be read / bad arguments.
int cmdCompare(int argc, char** argv) {
    std::vector<std::string> pos;
    compare::Options o;
    std::string frames, diff, report;
    bool quiet = false;
    for (int i = 2; i < argc; ++i) {
        const std::string s = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + s);
            return argv[++i];
        };
        if (s == "-f" || s == "--frames") frames = next();
        else if (s == "--tolerance") o.tolerance = std::stod(next());
        else if (s == "--fail-percent") o.failPercent = std::stod(next());
        else if (s == "--channels") o.channels = split(next(), ',');
        else if (s == "--diff") diff = next();
        else if (s == "--json") report = next();
        else if (s == "-q" || s == "--quiet") quiet = true;
        else pos.push_back(s);
    }
    if (pos.size() != 2) { usage(); return 2; }
    std::vector<double> list;
    if (!frames.empty()) {
        std::string err;
        if (!parseFrameList(frames, list, &err)) { std::cerr << "bad frame list: " << err << "\n"; return 2; }
    } else {
        if (compare::framePath(pos[0], 1) != pos[0] || compare::framePath(pos[1], 1) != pos[1]) {
            std::cerr << "sequence paths need -f (the frames to compare)\n";
            return 2;
        }
        list.push_back(0);
    }
    json out;
    out["test"] = pos[0];
    out["reference"] = pos[1];
    out["tolerance"] = o.tolerance;
    out["fail_percent"] = o.failPercent;
    out["frames"] = json::array();
    int failed = 0, unreadable = 0;
    ReadOptions raw;
    raw.raw = true;  // compare the values as stored (scene-linear EXR; code values in integer files)
    for (double f : list) {
        const long fr = std::lround(f);
        const std::string tp = frames.empty() ? pos[0] : compare::framePath(pos[0], fr);
        const std::string rp = frames.empty() ? pos[1] : compare::framePath(pos[1], fr);
        json fj = {{"frame", fr}, {"test", tp}, {"reference", rp}};
        compare::Result r;
        try {
            const ExrFile a = readImage(tp, raw), b = readImage(rp, raw);
            r = compare::images(a, b, o, diff.empty() ? "" : compare::framePath(diff, fr));
            fj.update(r.toJson());
        } catch (const std::exception& e) {
            ++unreadable;
            fj["pass"] = false;
            fj["error"] = e.what();
            if (!quiet) std::printf("frame %-6ld ERROR  %s\n", fr, e.what());
            out["frames"].push_back(fj);
            continue;
        }
        if (!r.pass) ++failed;
        if (!quiet || !r.pass) {
            std::printf("frame %-6ld %s  max %.6g", fr, r.pass ? "ok  " : "FAIL", r.maxError);
            if (r.maxError > 0) std::printf(" (%s at %d,%d)", r.worstChannel.c_str(), r.worstX, r.worstY);
            std::printf("  over %.4g: %.3f%%", o.tolerance, r.overPercent);
            for (const auto& [name, st] : r.channels) std::printf("  %s %.1fdB", name.c_str(), st.psnr);
            if (!r.problem.empty()) std::printf("  [%s]", r.problem.c_str());
            std::printf("\n");
        }
        out["frames"].push_back(fj);
    }
    out["pass"] = failed == 0 && unreadable == 0;
    out["failed"] = failed;
    out["unreadable"] = unreadable;
    if (!report.empty()) {
        std::ofstream f(report);
        if (!f) { std::cerr << "cannot write " << report << "\n"; return 2; }
        f << out.dump(2) << "\n";
    }
    std::printf("%s: %zu frame(s), %d differ, %d unreadable\n", out["pass"].get<bool>() ? "PASS" : "FAIL", list.size(), failed,
                unreadable);
    return unreadable ? 2 : failed ? 1 : 0;
}

// The frame numbers of a "name.####.ext" / "name.%04d.ext" sequence that exist on disk (sorted).
std::vector<long> findSequenceFrames(const std::string& pattern) {
    namespace fs = std::filesystem;
    std::vector<long> found;
    const fs::path p(pattern);
    const std::string name = p.filename().string();
    std::string prefix, suffix;
    size_t hash = name.find('#');
    if (hash != std::string::npos) {
        size_t end = hash;
        while (end < name.size() && name[end] == '#') ++end;
        prefix = name.substr(0, hash);
        suffix = name.substr(end);
    } else {
        size_t pc = name.find('%');
        size_t d = pc == std::string::npos ? pc : name.find('d', pc);
        if (d == std::string::npos) return found;
        prefix = name.substr(0, pc);
        suffix = name.substr(d + 1);
    }
    const fs::path dir = p.has_parent_path() ? p.parent_path() : fs::path(".");
    std::error_code ec;
    for (auto& entry : fs::directory_iterator(dir, ec)) {
        const std::string f = entry.path().filename().string();
        if (f.size() <= prefix.size() + suffix.size() || f.compare(0, prefix.size(), prefix) != 0 ||
            f.compare(f.size() - suffix.size(), suffix.size(), suffix) != 0)
            continue;
        const std::string mid = f.substr(prefix.size(), f.size() - prefix.size() - suffix.size());
        if (mid.empty() || !std::all_of(mid.begin(), mid.end(), [](char c) { return std::isdigit((unsigned char)c) || c == '-'; })) continue;
        try { found.push_back(std::stol(mid)); } catch (...) {}
    }
    std::sort(found.begin(), found.end());
    return found;
}

// Rebuilt frames lose grain (interpolating averages two frames' grain): set the repair comp's
// Regrain intensity so their measured noise matches the rest of the shot. Grain adds variance, so
// noise^2 = base^2 + (k * intensity)^2: measure at 0 and at a test intensity, solve, refine once.
void calibrateRegrain(const qc::Report& report, const qc::Options& o) {
    if (report.rebuilt.empty()) return;
    std::vector<double> noise;
    for (auto& f : report.frames)
        if (f.ok && !std::binary_search(report.rebuilt.begin(), report.rebuilt.end(), f.frame)) noise.push_back(f.noise);
    if (noise.empty()) return;
    std::sort(noise.begin(), noise.end());
    const double target = noise[noise.size() / 2];
    auto comp = load(report.repairComp);
    Node* g = comp->find("Regrain");
    if (!g) return;
    Engine e(engineOpts(Args{}));
    const double f = (double)report.rebuilt.front();
    auto measure = [&](double amount) {
        g->params.data["intensity"] = json::array({amount, amount, amount});
        g->paramsChanged();
        e.clearMemo();
        const Format fmt = g->format(e, f);
        return qc::analyzeFrame(*e.renderRegion(g, f, fmt.box()), fmt, o).noise;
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
    json c;
    {
        std::ifstream in(report.repairComp);
        c = json::parse(in);
    }
    for (auto& n : c["nodes"])
        if (n["name"] == "Regrain") n["params"]["intensity"] = json::array({amount, amount, amount});
    std::ofstream out(report.repairComp);
    out << c.dump(2) << "\n";
    std::printf("regrain: rebuilt frames' noise %.5f, the shot's %.5f -> grain intensity %.3f\n", base, target, amount);
}

// Plate / render QC: bad values, flicker, repeated, soft or noisy frames, stuck pixels, blocking...
int cmdQc(int argc, char** argv) {
    std::vector<std::string> pos;
    qc::Options o;
    std::string frames, compPath, nodeName, jsonPath, htmlPath;
    bool quiet = false, fix = false, render = false;
    qc::RepairOptions ro;
    for (int i = 2; i < argc; ++i) {
        const std::string s = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) throw std::runtime_error("missing value for " + s);
            return argv[++i];
        };
        if (s == "-f" || s == "--frames") frames = next();
        else if (s == "--comp") compPath = next();
        else if (s == "--node") nodeName = next();
        else if (s == "--json") jsonPath = next();
        else if (s == "--html") htmlPath = next();
        else if (s == "--flicker") o.flickerPercent = std::stod(next());
        else if (s == "--soft") o.softPercent = std::stod(next());
        else if (s == "--noise") o.noisePercent = std::stod(next());
        else if (s == "--blocking") o.blockiness = std::stod(next());
        else if (s == "--clip") o.clipPercent = std::stod(next());
        else if (s == "--outlier") o.outlierRatio = std::stod(next());
        else if (s == "--negatives-are-errors") o.negativesAreErrors = true;
        else if (s == "--fix") fix = true;
        else if (s == "--render") fix = render = true;
        else if (s == "--fix-dir") ro.dir = next();
        else if (s == "--rife") ro.interpolator = "RIFE";
        else if (s == "--no-fix") for (auto& c : split(next(), ',')) ro.skip.insert(c);
        else if (s == "--fix-negatives") ro.fixNegatives = true;
        else if (s == "-q" || s == "--quiet") quiet = true;
        else pos.push_back(s);
    }
    const bool fromComp = !compPath.empty();
    if (fromComp ? nodeName.empty() : pos.size() != 1) { usage(); return 2; }
    if (fix && (fromComp || compare::framePath(pos[0], 1) == pos[0])) {
        std::cerr << "--fix works on an image sequence (plate.####.exr): run qc on a Write's output to repair a render\n";
        return 2;
    }

    std::vector<double> list;
    std::unique_ptr<Comp> comp;
    Node* node = nullptr;
    if (fromComp) {
        comp = load(compPath);
        node = comp->find(nodeName);
        if (!node) { std::cerr << "no node named " << nodeName << "\n"; return 2; }
    }
    if (!frames.empty()) {
        std::string err;
        if (!parseFrameList(frames, list, &err)) { std::cerr << "bad frame list: " << err << "\n"; return 2; }
    } else if (fromComp) {
        for (double f = comp->firstFrame; f <= comp->lastFrame; f += 1.0) list.push_back(f);
    } else if (compare::framePath(pos[0], 1) == pos[0]) {
        list.push_back(0);  // a single image
    } else {
        const std::vector<long> found = findSequenceFrames(pos[0]);
        if (found.empty()) { std::cerr << "no frames found for " << pos[0] << " (give -f for the range)\n"; return 2; }
        for (long f = found.front(); f <= found.back(); ++f) list.push_back((double)f);  // gaps show as missing
    }

    std::unique_ptr<Engine> engine;
    if (fromComp) engine = std::make_unique<Engine>(engineOpts(Args{}));
    const std::string source = fromComp ? compPath + " : " + nodeName : pos[0];
    // Check `pattern` (or the comp node) at every frame of the list.
    auto checkFrames = [&](const std::string& pattern, bool useComp) {
    std::vector<qc::FrameStats> stats;
    for (double f : list) {
        const long fr = std::lround(f);
        qc::FrameStats st;
        st.frame = fr;
        st.source = useComp ? nodeName : compare::framePath(pattern, fr);
        auto t0 = std::chrono::steady_clock::now();
        try {
            if (useComp) {
                const Format fmt = node->format(*engine, f);
                ImagePtr img = engine->renderRegion(node, f, fmt.box());
                st = qc::analyzeFrame(*img, fmt, o);
            } else {
                if (!std::filesystem::exists(st.source)) throw std::runtime_error("missing file " + st.source);
                const ExrFile file = readImage(st.source);
                st = qc::analyzeFrame(*file.image, file.format, o);
            }
            st.frame = fr;
            st.source = useComp ? nodeName : compare::framePath(pattern, fr);
        } catch (const std::exception& e) {
            st.ok = false;
            st.error = e.what();
        }
        if (!quiet) {
            const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
            if (st.ok)
                std::printf("frame %-6ld luma %.4f  sharp %.4f  noise %.5f  nan %lld  hot %lld  (%.0f ms)\n", fr, st.meanLuma,
                            st.sharpness, st.noise, st.nan + st.inf, st.hotPixels, ms);
            else
                std::printf("frame %-6ld ERROR %s\n", fr, st.error.c_str());
            std::fflush(stdout);
        }
        stats.push_back(std::move(st));
    }
    return stats;
    };

    qc::Report report = qc::buildReport(checkFrames(fromComp ? std::string() : pos[0], fromComp), source, o);
    if (!quiet) std::printf("\n");
    auto printIssues = [](const qc::Report& r) {
        for (auto& i : r.issues)
            std::printf("%-6s %-7s %-12s %s\n", i.allFrames ? "all" : std::to_string(i.frame).c_str(), i.severity.c_str(),
                        i.check.c_str(), i.message.c_str());
    };
    printIssues(report);

    if (fix && !report.issues.empty()) {
        namespace fs = std::filesystem;
        ro.platePattern = fs::absolute(pos[0]).lexically_normal().string();
        if (ro.dir.empty()) ro.dir = (fs::path(ro.platePattern).parent_path() / "qc_repair").string();
        ro.dir = fs::absolute(ro.dir).lexically_normal().string();
        if (fs::path(ro.dir) == fs::path(ro.platePattern).parent_path()) {
            std::cerr << "--fix-dir is the plate's own folder: the repaired frames would overwrite the originals\n";
            return 2;
        }
        fs::create_directories(ro.dir);
        const json repairComp = qc::planRepair(report, ro);
        {
            std::ofstream f(report.repairComp);
            if (!f) { std::cerr << "cannot write " << report.repairComp << "\n"; return 2; }
            f << repairComp.dump(2) << "\n";
        }
        calibrateRegrain(report, o);
        std::printf("\nrepair plan (%s):\n", report.repairComp.c_str());
        for (auto& i : report.issues)
            std::printf("  %-6s %-12s %s %s\n", i.allFrames ? "all" : std::to_string(i.frame).c_str(), i.check.c_str(),
                        i.fixable ? "->" : "!!", i.fix.c_str());
        if (render) {
            auto rc = load(report.repairComp);
            Node* w = rc->find("Write_repaired");
            if (!w) throw std::runtime_error("the repair comp has no Write_repaired");
            Engine re(engineOpts(Args{}));
            std::printf("\nrendering %s\n", report.repairedPattern.c_str());
            w->beginExecute(re, list.front(), list.back());
            try {
                for (double f : list) {
                    auto t0 = std::chrono::steady_clock::now();
                    w->execute(re, f);
                    if (!quiet)
                        std::printf("frame %ld  %.0f ms\n", std::lround(f),
                                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
                    std::fflush(stdout);
                }
            } catch (...) {
                w->finishExecute(false);
                throw;
            }
            w->finishExecute(true);
            std::printf("\nchecking the repaired frames\n");
            auto after = std::make_shared<qc::Report>(qc::buildReport(checkFrames(report.repairedPattern, false), report.repairedPattern, o));
            printIssues(*after);
            qc::markAfter(report, *after);
            report.after = after;
            int fixed = 0;
            for (auto& i : report.issues) fixed += i.after == "fixed";
            std::printf("repairs: %d of %zu issue(s) fixed; repaired frames %s\n", fixed, report.issues.size(),
                        after->pass() ? "PASS" : "FAIL");
        }
    }
    if (!jsonPath.empty()) {
        std::ofstream f(jsonPath);
        if (!f) { std::cerr << "cannot write " << jsonPath << "\n"; return 2; }
        f << report.toJson().dump(2) << "\n";
    }
    if (!htmlPath.empty()) {
        std::ofstream f(htmlPath);
        if (!f) { std::cerr << "cannot write " << htmlPath << "\n"; return 2; }
        f << report.toHtml();
    }
    std::printf("%s%s: %zu frame(s), %d error(s), %d warning(s)\n", report.after ? "original " : "", report.pass() ? "PASS" : "FAIL",
                report.frames.size(), report.errors, report.warnings);
    if (report.after) {
        std::printf("repaired %s: %d error(s), %d warning(s)  (%s)\n", report.after->pass() ? "PASS" : "FAIL", report.after->errors,
                    report.after->warnings, report.repairedPattern.c_str());
        return report.after->pass() ? 0 : 1;  // a repaired sequence that passes is a pass
    }
    return report.pass() ? 0 : 1;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "--version") {
        std::cout << "Welder " << update::displayVersion() << '\n';
        return 0;
    }
    strata::brand::aliasEnv();
    if (argc >= 2 && std::string(argv[1]) == "mcp") mcp::takeStdout();  // (before plugins can print)
    registerBuiltinNodes();
    registerOfxPlugins();
    if (argc < 2) { usage(); return 2; }
    std::string cmd = argv[1];
    try {
        if (cmd == "python") return cmdPython(argc, argv);  // (its arguments are the script's)
        if (cmd == "mcp") return cmdMcp(argc, argv);
        if (cmd == "stress") return stress::run(argc, argv, 2);
        if (cmd == "compare") return cmdCompare(argc, argv);
        if (cmd == "qc") return cmdQc(argc, argv);
        Args a = parseArgs(argc, argv, 2);
        if (!a.pathMappings.empty()) {
            std::ifstream mappings(a.pathMappings);
            if (!mappings) throw std::runtime_error("cannot read path mappings: " + a.pathMappings);
            netpath::setSubstitutions(json::parse(mappings).get<std::vector<std::pair<std::string,std::string>>>());
        }
        if (cmd == "render") return cmdRender(a);
        if (cmd == "node") return cmdNode(a);
        if (cmd == "info") return cmdInfo(a);
        if (cmd == "nk") return cmdNk(a);
        if (cmd == "bench") return cmdBench(a);
        if (cmd == "gpu-bench") return cmdGpuBench(a);
        if (cmd == "types") {
            for (auto& t : NodeRegistry::instance().types()) std::printf("%s\n", t.c_str());
            return 0;
        }
        if (cmd == "ofx-list") {
            for (auto& d : a.pos) addOfxSearchPath(d);
            listOfxPlugins(std::cout);
            return 0;
        }
        if (cmd == "-h" || cmd == "--help" || cmd == "help") { usage(); return 0; }
        usage();
        return 2;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
