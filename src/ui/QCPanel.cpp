// Plate QC in the editor: the QCCheck node's panel. "Check shot" analyses every frame of the node's
// input (io/QC.h), "Repair" puts the repair nodes into the graph after that input (io/QCRepair.h),
// matches their grain and checks the repaired result. No command line needed.
//
// Jobs run on a copy of the comp (taken when the button is pressed), on a thread of their own, so
// the editor stays free and a job never touches the live comp: results come back to the UI thread,
// which makes every change through app.edit (one undo step).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>

#include "PanelKit.h"
#include "Panels.h"
#include "core/CacheDir.h"
#include "core/Engine.h"
#include "io/QC.h"
#include "io/QCRepair.h"
#include "ml/ML.h"
#include "nodes/NodeUtils.h"

namespace strata::ui {

namespace {

namespace fs = std::filesystem;

struct RepairChoice {
    bool frames = true, pixels = true, flicker = true, negatives = false;
};

// One QC job at a time (they're heavy); its results stay with the node it ran for.
struct QCJob {
    std::mutex m;
    std::thread th;
    std::atomic<bool> cancel{false};
    std::atomic<bool> running{false};
    uint64_t compLoads = 0;
    std::string node;        // the QCCheck node
    std::string phase;       // what it's doing, for the panel
    int done = 0, total = 0;
    std::string error;
    // results, per QCCheck node
    std::map<std::string, std::shared_ptr<qc::Report>> reports;   // the last check
    std::map<std::string, std::string> repairOutput;               // the last repair node
    std::map<std::string, std::string> repairSource;               // the node the repairs follow (the plate)
    std::map<std::string, double> regrain;                         // measured, waiting to be set
    std::map<std::string, std::string> regrainNode;
    std::map<std::string, RepairChoice> choice;
    // a repair waiting for its nodes to land in the comp before its check starts
    std::string pendingAfter;

    ~QCJob() {
        cancel = true;
        if (th.joinable()) th.join();  // the job owns its comp copy: nothing of the app is touched
    }
};
QCJob& job() {
    static QCJob j;
    return j;
}


// A copy of the comp, safe to render on another thread.
std::shared_ptr<Comp> snapshot(App& app) {
    std::shared_lock<std::shared_timed_mutex> l(app.compM);
    if (!app.comp) return nullptr;
    std::shared_ptr<Comp> c(Comp::fromJson(app.comp->toJson(), app.comp->baseDir).release());
    c->scriptPath = app.comp->scriptPath;
    return c;
}

// The frames a node's input covers (its own range, else the project's).
std::pair<long, long> rangeOf(App& app, Node* src) {
    auto r = nodeFrameRange(src);
    auto vr = app.visibleRange();
    long a = std::lround(r ? r->first : vr.first), b = std::lround(r ? r->second : vr.second);
    if (b < a) std::swap(a, b);
    return {a, b};
}

// Every frame of `node` in the copy, measured. Missing / failing frames are recorded as such.
// sourceFiles: a frame whose file is missing counts as missing (the check of the plate); off for the
// check of the repairs, which rebuild those frames (their metadata still names the missing file).
std::vector<qc::FrameStats> measure(Comp& c, const std::string& node, long first, long last, const qc::Options& o,
                                    const std::string& phase, bool sourceFiles = true) {
    EngineOptions eo;
    eo.cacheBytes = size_t(512) << 20;
    Engine e(eo);
    std::vector<qc::FrameStats> out;
    QCJob& j = job();
    {
        std::lock_guard<std::mutex> l(j.m);
        j.phase = phase;
        j.done = 0;
        j.total = (int)(last - first + 1);
    }
    json lastMd = json::object();
    for (long f = first; f <= last && !j.cancel; ++f) {
        qc::FrameStats st;
        try {
            Node* n = c.find(node);
            if (!n) throw std::runtime_error(node + " is gone");
            json md = n->metadata((double)f);
            if (const std::string gone = qc::missingFile(md); !gone.empty()) {
                if (sourceFiles) throw std::runtime_error("missing file " + gone);
                md = lastMd;  // a rebuilt frame: made from its neighbours, so their colour space, rate, ...
                md.erase("timecode");  // ... but not their timecode
                md.erase("exr/timeCode");
            } else {
                lastMd = md;
            }
            const Format fmt = n->format(e, (double)f);
            e.clearMemo();
            st = qc::analyzeFrame(*e.renderRegion(n, (double)f, fmt.box()), fmt, o);
            qc::applyMetadata(st, md);
        } catch (const std::exception& ex) {
            st.ok = false;
            st.error = ex.what();
        }
        st.frame = f;
        st.source = node;
        out.push_back(std::move(st));
        std::lock_guard<std::mutex> l(j.m);
        ++j.done;
    }
    return out;
}

// What the shot should be, from the QCCheck node (saved with the comp; set in its panel).
qc::Options optionsOf(const Node* n) {
    qc::Options o;
    const std::string cs = n->params.str("expect_colorspace", "");
    if (cs != "any") o.expectColorspace = cs;
    // unset: the project's frame rate and range
    const double fps = n->comp ? n->comp->fps : 0;
    const double a = n->comp ? n->comp->firstFrame : 0, b = n->comp ? n->comp->lastFrame : -1;
    if (n->params.flag("expect_fps_on", true)) o.expectFps = n->params.num("expect_fps", 0, fps);
    if (n->params.flag("expect_range_on", true)) {
        o.expectFirst = std::lround(n->params.num("expect_first", 0, a));
        o.expectLast = std::lround(n->params.num("expect_last", 0, b));
    }
    return o;
}

void finish(const std::string& err = "") {
    QCJob& j = job();
    std::lock_guard<std::mutex> l(j.m);
    j.running = false;
    j.error = err;
}

std::map<std::string, std::shared_ptr<std::map<std::string, std::string>>>& pendingNameMaps() {
    static std::map<std::string, std::shared_ptr<std::map<std::string, std::string>>> m;
    return m;
}

// Node names are only unique inside one comp. Retire any in-flight result when a new shot opens.
void syncQCComp(const App& app) {
    QCJob& j = job();
    if (j.compLoads == app.compLoads) return;
    std::lock_guard<std::mutex> lock(j.m);
    j.compLoads = app.compLoads;
    j.cancel = true;
    j.node.clear();
    j.reports.clear();
    j.repairOutput.clear();
    j.repairSource.clear();
    j.regrain.clear();
    j.regrainNode.clear();
    j.choice.clear();
    j.pendingAfter.clear();
    pendingNameMaps().clear();
}

void startCheck(App& app, Node* qcNode) {
    syncQCComp(app);
    QCJob& j = job();
    if (j.running) return;
    Node* src = qcNode->input(0);
    if (!src) return;
    auto c = snapshot(app);
    if (!c) return;
    if (j.th.joinable()) j.th.join();
    const auto [first, last] = rangeOf(app, src);
    const std::string node = qcNode->name, input = src->name;
    const qc::Options opts = optionsOf(qcNode);
    {
        std::lock_guard<std::mutex> l(j.m);
        j.running = true;
        j.node = node;
        j.error.clear();
        j.reports.erase(node);
    }
    j.cancel = false;
    j.th = std::thread([c, node, input, opts, first = first, last = last] {
        try {
            const qc::Options& o = opts;
            auto frames = measure(*c, input, first, last, o, "checking");
            if (job().cancel) return finish("stopped");
            auto r = std::make_shared<qc::Report>(qc::buildReport(std::move(frames), input, o));
            std::lock_guard<std::mutex> l(job().m);
            if (!job().cancel) job().reports[node] = r;
        } catch (const std::exception& ex) {
            return finish(ex.what());
        }
        finish();
    });
}

// After the repair nodes are in the comp: measure the grain for the rebuilt frames, then check the
// repaired result against the original report.
void startAfterCheck(App& app, const std::string& node) {
    QCJob& j = job();
    if (j.running) return;
    qc::Options opts;
    {
        std::shared_lock<std::shared_timed_mutex> l(app.compM);
        if (Node* q = app.comp ? app.comp->find(node) : nullptr) opts = optionsOf(q);
    }
    std::shared_ptr<qc::Report> orig;
    std::string output, regrainName;
    {
        std::lock_guard<std::mutex> l(j.m);
        orig = j.reports[node];
        output = j.repairOutput[node];
        regrainName = j.regrainNode[node];
    }
    if (!orig || output.empty() || orig->frames.empty()) return;
    auto c = snapshot(app);
    if (!c) return;
    if (j.th.joinable()) j.th.join();
    {
        std::lock_guard<std::mutex> l(j.m);
        j.running = true;
        j.node = node;
        j.error.clear();
    }
    j.cancel = false;
    const long first = orig->frames.front().frame, last = orig->frames.back().frame;
    j.th = std::thread([c, node, output, regrainName, orig, first, last, opts] {
        try {
            const qc::Options& o = opts;
            if (!regrainName.empty()) {
                if (Node* g = c->find(regrainName)) {
                    {
                        std::lock_guard<std::mutex> l(job().m);
                        job().phase = "matching the grain";
                        job().done = 0;
                        job().total = 1;
                    }
                    EngineOptions eo;
                    eo.cacheBytes = size_t(512) << 20;
                    Engine e(eo);
                    const double amount = qc::calibrateRegrain(e, g, *orig, o);
                    std::lock_guard<std::mutex> l(job().m);
                    if (!job().cancel) job().regrain[node] = amount;
                }
            }
            auto frames = measure(*c, output, first, last, o, "checking the repairs", false);
            if (job().cancel) return finish("stopped");
            auto after = std::make_shared<qc::Report>(qc::buildReport(std::move(frames), output, o));
            auto marked = std::make_shared<qc::Report>(*orig);
            qc::markAfter(*marked, *after);
            marked->after = after;
            std::lock_guard<std::mutex> l(job().m);
            if (!job().cancel) job().reports[node] = marked;
        } catch (const std::exception& ex) {
            return finish(ex.what());
        }
        finish();
    });
}

// Where a node's repair masks go: beside the saved comp, else in the cache.
std::string repairDir(App& app, const std::string& node) {
    fs::path base;
    if (app.comp && !app.comp->scriptPath.empty()) base = fs::path(app.comp->scriptPath).parent_path() / "qc_repair";
    else base = fs::path(cacheDir("qc_repair"));
    return (base / node).string();
}

// Plan the repairs for `qcNode`'s last report and put them into the graph after its input.
void repair(App& app, Node* qcNode) {
    QCJob& j = job();
    Node* src = qcNode->input(0);
    std::shared_ptr<qc::Report> rep;
    RepairChoice ch;
    {
        std::lock_guard<std::mutex> l(j.m);
        rep = j.reports[qcNode->name];
        ch = j.choice[qcNode->name];
    }
    if (!rep || !src || j.running) return;
    if (rep->source != src->name) {
        app.message(qcNode->name + ": input changed, check the shot again before repairing");
        return;
    }
    qc::RepairOptions ro;
    ro.sourceNode = src->name;
    ro.dir = repairDir(app, qcNode->name);
    ro.fixNegatives = ch.negatives;
    if (!ch.frames) ro.skip.insert({"missing", "duplicate", "soft", "black"});
    if (!ch.pixels) ro.skip.insert({"hot_pixel", "nan"});
    if (!ch.flicker) ro.skip.insert("flicker");
    auto planned = std::make_shared<qc::Report>(*rep);
    planned->after.reset();
    for (auto& i : planned->issues) i.after.clear();
    json plan;
    try {
        plan = qc::planRepair(*planned, ro);
    } catch (const std::exception& ex) {
        app.message(qcNode->name + ": " + ex.what());
        return;
    }
    bool any = false;
    for (auto& i : planned->issues) any = any || i.fixable;
    if (!any) {
        app.message(qcNode->name + ": nothing to repair with the repairs chosen");
        return;
    }
    // Lay the nodes out to the right of the source, one row each in chain order: the main line in one
    // column, what feeds it from the side (masks, the rebuilt frames) in the next. Reads are taller
    // (their thumbnail).
    const float sx = src->ui.value("x", 0.0f), sy = src->ui.value("y", 0.0f);
    json nodes = plan["nodes"];
    float y = sy, rowsH = 0;
    for (auto& n : nodes) {
        const bool side = n["ui"].value("x", 0) != 0;
        n["ui"] = {{"x", sx + (side ? 420 : 230)}, {"y", y}};
        const float h = n["type"] == "Read" ? 110.0f : 60.0f;
        y += h;
        rowsH += h;
    }
    const int row = (int)std::lround(rowsH / 70.0f);
    const std::string output = plan["output"].get<std::string>(), qcName = qcNode->name, srcName = src->name;
    auto names = std::make_shared<std::map<std::string, std::string>>();
    app.checkpoint();
    app.edit([nodes, output, srcName, names, sx, sy, row, &app, load = app.compLoads](Comp& c) {
        if (app.compLoads != load) return;
        Node* S = c.find(srcName);
        if (!S) return;
        const std::vector<Node*> users = c.outputsOf(S);  // before the repairs: they move onto the repaired output
        std::vector<std::pair<Node*, const json*>> made;
        for (auto& n : nodes) {
            Node* x = c.addNode(n["type"].get<std::string>(), n["name"].get<std::string>(), n.value("params", json::object()), n["ui"]);
            x->group = S->group;
            (*names)[n["name"].get<std::string>()] = x->name;
            made.push_back({x, &n});
        }
        auto resolve = [&](const std::string& nm) {
            auto it = names->find(nm);
            return c.find(it != names->end() ? it->second : nm);
        };
        for (auto& [x, n] : made)
            if (n->contains("inputs"))
                for (size_t k = 0; k < (*n)["inputs"].size(); ++k) c.setInput(x, (int)k, resolve((*n)["inputs"][k].get<std::string>()));
        Node* out = resolve(output);
        for (Node* u : users)
            for (size_t k = 0; k < u->inputs.size(); ++k)
                if (u->inputs[k] == S) c.setInput(u, (int)k, out);
        // a backdrop around them, so they read as one thing (and move together)
        Node* bd = c.addNode("Backdrop", "QC_repairs",
                             {{"label", "QC repairs (Ctrl+Z removes them)"}, {"color", json::array({0.30, 0.42, 0.34, 1})}},
                             {{"x", sx + 190}, {"y", sy - 50}, {"w", 400}, {"h", 70 * row + 100}});
        bd->group = S->group;
    });
    {
        std::lock_guard<std::mutex> l(j.m);
        j.reports[qcName] = planned;
        j.pendingAfter = qcName;
        // the real names are known once the edit has run: kept by the pending step below
        j.repairOutput[qcName] = output;
        j.repairSource[qcName] = srcName;
        j.regrainNode[qcName] = planned->rebuilt.empty() ? "" : "Regrain";
    }
    // (the edit renames on clashes: pollQC resolves the names once it has landed)
    pendingNameMaps()[qcName] = names;
    app.message(qcName + ": repair nodes added after " + srcName + " - checking the result");
}

void saveReport(App& app, const std::string& node, const qc::Report& r) {
    const fs::path dir = repairDir(app, node);
    std::error_code ec;
    fs::create_directories(dir, ec);
    const fs::path p = dir / "qc_report.html";
    std::ofstream f(p);
    if (!f) {
        app.message("can't write " + p.string());
        return;
    }
    f << r.toHtml();
    f.close();
    ml::openFolder(p.string());
    app.message("QC report: " + p.string());
}

ImVec4 sevColor(const std::string& s) { return s == "error" ? ImVec4(1, 0.42f, 0.36f, 1) : ImVec4(1, 0.72f, 0.3f, 1); }

}  // namespace

// UI thread, once per frame (from the panel): start the check of a repair once its nodes are in,
// and set the measured grain.
static void pollQC(App& app) {
    syncQCComp(app);
    QCJob& j = job();
    std::string pending;
    std::map<std::string, double> grain;
    {
        std::lock_guard<std::mutex> l(j.m);
        pending = j.pendingAfter;
        grain.swap(j.regrain);
    }
    for (auto& [node, amount] : grain) {
        std::string g;
        {
            std::lock_guard<std::mutex> l(j.m);
            g = j.regrainNode[node];
        }
        if (g.empty()) continue;
        app.edit([g, amount, &app, load = app.compLoads](Comp& c) {  // part of the repair's undo step
            if (app.compLoads != load) return;
            if (Node* x = c.find(g); x && x->type == "Grain") {
                x->params.data["intensity"] = json::array({amount, amount, amount});
                x->paramsChanged();
            }
        });
    }
    if (!pending.empty() && !app.editsPending() && !j.running) {
        auto& maps = pendingNameMaps();
        auto it = maps.find(pending);
        {
            std::lock_guard<std::mutex> l(j.m);
            j.pendingAfter.clear();
            if (it != maps.end() && it->second) {
                auto& nm = *it->second;
                if (nm.count(j.repairOutput[pending])) j.repairOutput[pending] = nm[j.repairOutput[pending]];
                if (!j.regrainNode[pending].empty() && nm.count(j.regrainNode[pending])) j.regrainNode[pending] = nm[j.regrainNode[pending]];
            }
        }
        startAfterCheck(app, pending);
    }
}

void drawQCPanel(App& app, UiState& ui, Node* n) {
    (void)ui;
    QCJob& j = job();
    pollQC(app);
    const std::string name = n->name;
    bool running;
    std::string jobNode, phase, error;
    int done, total;
    std::shared_ptr<qc::Report> rep;
    RepairChoice* ch;
    {
        std::lock_guard<std::mutex> l(j.m);
        running = j.running;
        jobNode = j.node;
        phase = j.phase;
        done = j.done;
        total = j.total;
        error = jobNode == name ? j.error : "";
        rep = j.reports.count(name) ? j.reports[name] : nullptr;
        ch = &j.choice[name];
    }
    const bool mine = running && jobNode == name;
    Node* src = n->input(0);

    ImGui::TextDisabled("Checks every frame for broken pixels, flicker, missing, repeated and soft frames,");
    ImGui::TextDisabled("stuck pixels and compression damage, and repairs what it can.");
    ImGui::SeparatorText("Check");
    if (!src) {
        ImGui::TextColored(ImVec4(1, 0.7f, 0.3f, 1), "Connect the plate (a Read) to this node's input.");
        return;
    }
    const auto [first, last] = rangeOf(app, src);
    std::string plate = src->name;
    {
        std::lock_guard<std::mutex> l(j.m);
        if (j.repairOutput.count(name) && j.repairOutput[name] == src->name && j.repairSource.count(name)) plate = j.repairSource[name] + " + QC repairs";
    }
    ImGui::TextDisabled("shot");
    ImGui::SameLine(kit::labelWidth());
    ImGui::Text("%s, frames %ld - %ld", plate.c_str(), first, last);

    // ---- what the shot should be (saved on the node)
    {
        auto setParam = [&](const std::string& key, json v) {
            app.checkpoint();
            app.edit([name, key, v](Comp& c) {
                if (Node* x = c.find(name)) {
                    x->params.data[key] = v;
                    x->paramsChanged();
                }
            });
        };
        const double projFps = app.comp ? app.comp->fps : 24;
        const long pFirst = app.comp ? std::lround(app.comp->firstFrame) : first, pLast = app.comp ? std::lround(app.comp->lastFrame) : last;
        ImGui::TextDisabled("colour space");
        ImGui::SameLine(kit::labelWidth());
        {
            const std::string cur = n->params.str("expect_colorspace", "any");
            ImGui::SetNextItemWidth(190);
            if (kit::beginComboFlat("##qc_cs", cur == "any" ? "any (just consistent)" : cur.c_str())) {
                if (ImGui::Selectable("any (just consistent)", cur == "any")) setParam("expect_colorspace", "any");
                for (auto& c : qc::knownColorspaces())
                    if (ImGui::Selectable(c.c_str(), c == cur)) setParam("expect_colorspace", c);
                ImGui::EndCombo();
            }
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("The colour space the plate should be in. QC reads it from the files' metadata (EXR\n"
                                  "chromaticities, ACES flag or a colour space tag) and flags frames that differ.");
        }
        ImGui::TextDisabled("frame rate");
        ImGui::SameLine(kit::labelWidth());
        {
            bool on = n->params.flag("expect_fps_on", true);
            if (ImGui::Checkbox("##qc_fps_on", &on)) setParam("expect_fps_on", on);
            ImGui::SameLine();
            ImGui::BeginDisabled(!on);
            float fps = (float)n->params.num("expect_fps", 0, projFps);
            ImGui::SetNextItemWidth(70);
            ImGui::InputFloat("fps##qc_fps", &fps, 0, 0, "%.3g");
            if (ImGui::IsItemDeactivatedAfterEdit()) setParam("expect_fps", fps);
            ImGui::EndDisabled();
            if (!n->params.has("expect_fps") && on) {
                ImGui::SameLine();
                ImGui::TextDisabled("(the project's)");
            }
        }
        ImGui::TextDisabled("frame range");
        ImGui::SameLine(kit::labelWidth());
        {
            bool on = n->params.flag("expect_range_on", true);
            if (ImGui::Checkbox("##qc_range_on", &on)) setParam("expect_range_on", on);
            ImGui::SameLine();
            ImGui::BeginDisabled(!on);
            int a = (int)std::lround(n->params.num("expect_first", 0, (double)pFirst));
            int b = (int)std::lround(n->params.num("expect_last", 0, (double)pLast));
            ImGui::SetNextItemWidth(70);
            ImGui::InputInt("##qc_first", &a, 0);
            if (ImGui::IsItemDeactivatedAfterEdit()) setParam("expect_first", a);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(70);
            ImGui::InputInt("##qc_last", &b, 0);
            if (ImGui::IsItemDeactivatedAfterEdit()) setParam("expect_last", b);
            ImGui::EndDisabled();
            if (!n->params.has("expect_first") && on) {
                ImGui::SameLine();
                ImGui::TextDisabled("(the project's)");
            }
        }
    }

    ImGui::BeginDisabled(running);
    if (ImGui::Button(rep ? "Check again" : "Check shot")) startCheck(app, n);
    ImGui::EndDisabled();
    if (mine) {
        ImGui::SameLine();
        if (ImGui::Button("Stop")) j.cancel = true;
        ImGui::SameLine();
        ImGui::ProgressBar(total ? (float)done / total : 0.0f, ImVec2(160, 0));
        ImGui::TextDisabled("%s: frame %d of %d", phase.c_str(), done, total);
    } else if (running) {
        ImGui::SameLine();
        ImGui::TextDisabled("(%s is busy)", jobNode.c_str());
    }
    if (!error.empty() && !mine) ImGui::TextColored(ImVec4(1, 0.45f, 0.35f, 1), "%s", error.c_str());
    if (rep && rep->source != src->name && plate == src->name) rep.reset();
    if (!rep) {
        ImGui::TextDisabled("Results show here: click one to go to its frame.");
        return;
    }

    // ---- results
    ImGui::SeparatorText("Results");
    const bool fixedView = rep->after != nullptr;
    if (rep->issues.empty()) {
        ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.5f, 1), "PASS - no problems found in %zu frames", rep->frames.size());
    } else {
        ImGui::TextColored(rep->pass() ? ImVec4(0.45f, 0.85f, 0.5f, 1) : ImVec4(1, 0.42f, 0.36f, 1), "%s", rep->pass() ? "PASS" : "FAIL");
        ImGui::SameLine();
        ImGui::Text("%d error(s), %d warning(s) in %zu frames", rep->errors, rep->warnings, rep->frames.size());
        if (fixedView) {
            int fixed = 0;
            for (auto& i : rep->issues) fixed += i.after == "fixed";
            ImGui::TextColored(rep->after->pass() ? ImVec4(0.45f, 0.85f, 0.5f, 1) : ImVec4(1, 0.72f, 0.3f, 1),
                               "After repair: %d of %zu fixed - repaired result %s", fixed, rep->issues.size(),
                               rep->after->pass() ? "PASSES" : "still has problems");
        }
    }
    const bool planned = !rep->issues.empty() && !rep->issues.front().fix.empty();
    if (!rep->issues.empty()) {
        const int cols = 3 + (planned ? 1 : 0) + (fixedView ? 1 : 0);
        const float h = std::min(320.0f, ImGui::GetTextLineHeightWithSpacing() * (float)(rep->issues.size() + 1) + 8);
        if (ImGui::BeginTable("##qc_issues", cols, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_ScrollY |
                                                          ImGuiTableFlags_Resizable | ImGuiTableFlags_SizingStretchProp,
                              ImVec2(0, h))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("frame", ImGuiTableColumnFlags_WidthFixed, 56);
            ImGui::TableSetupColumn("problem", ImGuiTableColumnFlags_WidthFixed, 90);
            ImGui::TableSetupColumn("detail", ImGuiTableColumnFlags_WidthStretch, 3);
            if (planned) ImGui::TableSetupColumn("repair", ImGuiTableColumnFlags_WidthStretch, 3);
            if (fixedView) ImGui::TableSetupColumn("after", ImGuiTableColumnFlags_WidthFixed, 70);
            ImGui::TableHeadersRow();
            int idx = 0;
            for (auto& i : rep->issues) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::PushID(idx++);
                const std::string fl = i.allFrames ? "all" : std::to_string(i.frame);
                if (ImGui::Selectable(fl.c_str(), false, ImGuiSelectableFlags_SpanAllColumns)) {
                    if (!i.allFrames) {
                        app.frame = (double)i.frame;
                        app.requestView();
                    }
                    app.viewPipe(1, name);  // the problem, highlighted
                }
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s%s", i.allFrames ? "Shows this node in the viewer" : "Go to this frame and view it here",
                                      i.x >= 0 ? (" (the pixel at " + std::to_string(i.x) + ", " + std::to_string(i.y) + ")").c_str() : "");
                ImGui::TableNextColumn();
                ImGui::TextColored(sevColor(i.severity), "%s", i.check.c_str());
                ImGui::TableNextColumn();
                ImGui::TextWrapped("%s", i.message.c_str());
                if (planned) {
                    ImGui::TableNextColumn();
                    if (!i.fixable) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1, 0.72f, 0.3f, 1));
                    ImGui::TextWrapped("%s", i.fix.c_str());
                    if (!i.fixable) ImGui::PopStyleColor();
                }
                if (fixedView) {
                    ImGui::TableNextColumn();
                    if (i.after == "fixed") ImGui::TextColored(ImVec4(0.45f, 0.85f, 0.5f, 1), "fixed");
                    else ImGui::TextColored(ImVec4(1, 0.42f, 0.36f, 1), "remaining");
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::TextDisabled("Magenta in the viewer: broken pixels. Green: hot, stuck or dead pixels.");
    }
    if (ImGui::Button("Save report")) saveReport(app, name, *rep);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Writes the report (charts and every problem) and opens it in your browser");

    // ---- repair
    if (rep->issues.empty()) return;
    ImGui::SeparatorText("Repair");
    ImGui::TextDisabled("Repair with Welder's own nodes, only where needed:");
    kit::checkbox("missing, repeated, soft and broken frames", &ch->frames,
                  "Rebuilt from the good frames either side (optical flow), with the grain matched");
    kit::checkbox("bad pixels, stuck pixels, fireflies", &ch->pixels, "Filled in from the pixels around them");
    kit::checkbox("flicker", &ch->flicker, "Deflicker on the flicker frames only");
    kit::checkbox("negative values", &ch->negatives, "Usually valid in linear plates: off unless you know they're wrong");
    ImGui::BeginDisabled(running || planned);
    if (ImGui::Button("Repair")) repair(app, n);
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip(planned ? "Already repaired: Ctrl+Z removes the repair nodes, then Check again"
                                    : "Adds the repair nodes after %s (in a green backdrop) and checks the result.\n"
                                      "Everything below %s then uses the repaired frames. Ctrl+Z removes them.",
                          src->name.c_str(), src->name.c_str());
    if (fixedView) {
        ImGui::TextDisabled("The repairs are in the graph (green backdrop). Check each repaired frame by eye");
        ImGui::TextDisabled("(click its row), then render your comp as usual.");
    }
    if (planned)
        for (auto& i : rep->issues)
            if (!i.fixable) {
                ImGui::TextColored(ImVec4(1, 0.72f, 0.3f, 1), "Some problems need a new plate: see the repair column.");
                break;
            }
}

void qcTestStart(App& app, const std::string& node) {
    if (Node* n = app.node(node)) startCheck(app, n);
}
void qcTestRepair(App& app, const std::string& node) {
    if (Node* n = app.node(node)) repair(app, n);
}
bool qcTestBusy(App& app) {
    pollQC(app);  // (the panel may not be drawn)
    QCJob& j = job();
    std::lock_guard<std::mutex> l(j.m);
    return j.running || !j.pendingAfter.empty();
}
std::vector<std::string> qcTestSummary(const std::string& node) {
    QCJob& j = job();
    std::lock_guard<std::mutex> l(j.m);
    std::vector<std::string> r;
    if (!j.error.empty()) r.push_back("error: " + j.error);
    auto it = j.reports.find(node);
    if (it == j.reports.end() || !it->second) return r;
    const qc::Report& rep = *it->second;
    r.push_back(std::string(rep.pass() ? "PASS" : "FAIL") + " " + std::to_string(rep.errors) + " errors " + std::to_string(rep.warnings) + " warnings");
    for (auto& i : rep.issues)
        r.push_back((i.allFrames ? std::string("all") : std::to_string(i.frame)) + " " + i.check + " | " + i.fix + (i.after.empty() ? "" : " | " + i.after));
    if (rep.after) {
        r.push_back(std::string("repaired: ") + (rep.after->pass() ? "PASS" : "FAIL") + " " + std::to_string(rep.after->issues.size()) + " issues");
        for (auto& i : rep.after->issues)
            r.push_back("  repaired " + (i.allFrames ? std::string("all") : std::to_string(i.frame)) + " " + i.check + ": " + i.message);
    }
    return r;
}

}  // namespace strata::ui
