#include "core/NetPath.h"
#include "core/FileSave.h"
#include "core/Comp.h"
#include "color/Color.h"
#include "ui/PreferenceSettings.h"
#include <cstdio>
#include <stdexcept>
using namespace strata;
static int checks = 0;
static void check(bool ok, const char *name) {
    ++checks;
    if (!ok)
        throw std::runtime_error(name);
}
int main() {
    try {
        // Native projects created by older preference code used an empty config.
        auto native=Comp::fromJson({{"project",{{"color",{{"config",""},{"working","linear"},{"view","sRGB"}}}}},{"nodes",json::array()}},{});
        check(color::configOf(native.get())=="nuke-default","old empty-config projects retain native mode with OCIO installed");
        check(native->project.workingSpace=="linear" && native->project.viewerView=="sRGB","native migration preserves saved values");
        auto nativeCopy=Comp::fromJson(native->toJson(),{});
        check(color::configOf(nativeCopy.get())=="nuke-default","native migration survives reopening");
        auto explicitOcio=Comp::fromJson({{"project",{{"color",{{"config",""}}},{"settings",{{"color_management","OCIO"}}}}},{"nodes",json::array()}},{});
        check(color::configOf(explicitOcio.get())==color::kDefaultConfig,"explicit OCIO selection is preserved");
        if(color::haveOCIO()) {
            Comp comp;comp.project.workingSpace="old-missing-space";comp.project.integerSpace="old-missing-space";
            comp.project.settings["float_space"]="old-missing-space";
            color::selectProjectConfig(comp,color::kDefaultConfig);
            check(!color::canonical(color::configOf(&comp),comp.project.workingSpace).empty(),"config selection resolves a valid working role");
            check(!color::canonical(color::configOf(&comp),comp.project.integerSpace).empty(),"config selection resolves a valid integer role");
            check(comp.project.settings["float_space"]=="scene_linear","config selection resolves missing file defaults");
            check(comp.project.settings["color_management"]=="OCIO","config selection enables OCIO mode");
            const auto folder=std::filesystem::temp_directory_path()/"welder-ocio-shorthand";
            std::filesystem::create_directories(folder);const auto path=(folder/"config.ocio").generic_string();
            {std::ofstream file(path);file<<R"(ocio_profile_version: 2
roles:
  scene_linear: linear
file_rules:
  - !<Rule> {name: Default, colorspace: linear}
colorspaces:
  - !<ColorSpace>
    name: linear
    bitdepth: 32f
    isdata: false
    allocation: uniform
  - !<ColorSpace>
    name: Gamma2.2
    bitdepth: 32f
    isdata: false
    allocation: uniform
    to_scene_reference: !<ExponentTransform> {value: [3, 3, 3, 1]}
)";}
            color::reloadConfig(path);std::string error;auto curve=color::convert(path,"Gamma2.2","linear",&error);
            check(curve!=nullptr,"config-defined native spelling loads");float pixel[3]={.5f,.5f,.5f};curve->apply(pixel,1,3);
            check(std::fabs(pixel[0]-.125f)<1e-5,"supplied config curve overrides native shorthand");
            std::filesystem::remove(path);
        }
        auto defaults = ui::prefs::defaults();
        check(defaults.is_object(), "defaults");
        check(ui::prefs::normalize(json()) == defaults, "null settings restore defaults");
        auto p = ui::prefs::normalize({{"max_panels", -5},
                                       {"undo_size", 0},
                                       {"ui_font_size", 999},
                                       {"autosave_idle", -2},
                                       {"ui_font", false},
                                       {"gpu_enabled", "true"},
                                       {"disk_cache_gb", -8}});
        check(p["max_panels"] == 1, "panel count cannot underflow");
        check(p["undo_size"] == 1, "undo limit cannot underflow");
        check(p["ui_font_size"] == 32, "font upper bound");
        check(p["autosave_idle"] == 0, "idle bounds");
        check(p["ui_font"] == "Verdana", "wrong font type rejected");
        check(p["gpu_enabled"] == true, "wrong bool type rejected");
        check(p["disk_cache_gb"] == 0, "negative cache budget rejected");
        p = ui::prefs::normalize({{"ui_background", json::array({2, -3, .5, 1})},
                                  {"node_selected", json::array({"bad"})},
                                  {"path_substitutions", json::array({7, {{"windows", false}, {"linux", "/shots"}}})},
                                  {"node_colors", json::array({{{"match", 5}, {"color", json::array({"red"})}}})}});
        check(p["ui_background"] == json::array({1., 0., .5, 1.}), "color components bounded");
        check(p["node_selected"] == defaults["node_selected"], "malformed color rejected");
        check(p["path_substitutions"].size() == 1, "malformed table row rejected");
        check(p["path_substitutions"][0]["windows"] == "", "malformed path cell rejected");
        check(p["node_colors"][0]["color"] == json::array({.5, .5, .5, 1.}), "malformed node color rejected");
        json draft = defaults;
        draft["autosave_force"] = 90;
        draft["max_panels"] = 20;
        draft["splash_enabled"] = false;
        auto round = ui::prefs::normalize(json::parse(draft.dump()));
        check(round == draft, "all settings survive JSON round trip");
        check(defaults["max_panels"] == 10, "draft changes do not modify original");
        netpath::setSubstitutions({{"/show", "D:/show"}, {"/show/shot", "E:/specific"}});
        check(netpath::substitute("/show/shot/plate.exr") == "E:/specific/plate.exr", "longest path mapping wins");
        check(netpath::substitute("/showcase/plate.exr") == "/showcase/plate.exr", "only path component prefixes match");
        check(netpath::substitute("/show") == "D:/show", "exact path mapping");
        netpath::setSubstitutions({{"D:\\show\\", "/mnt/show/"}});
        check(netpath::substitute("d:/show/shot\\plate.exr") == "/mnt/show/shot/plate.exr", "Windows to Linux normalizes mixed separators");
        check(netpath::substitute("D:\\show\\shot\\plate.exr") == "/mnt/show/shot/plate.exr", "Windows source separators recognized on every host");
        check(netpath::substitute("D:/showcase/plate.exr") == "D:/showcase/plate.exr", "trailing slash cannot match partial folder");
        for (const auto& from : {"/show", "/show/"})
            for (const auto& to : {"D:/show", "D:/show/", "D:\\show\\"}) {
                netpath::setSubstitutions({{from, to}});
                check(netpath::substitute("/show/shot/plate.exr") == "D:/show/shot/plate.exr", "mapping joins folder and filename with one separator");
            }
        netpath::setSubstitutions({{"/", "D:/"}});
        check(netpath::substitute("/shot/plate.exr") == "D:/shot/plate.exr", "mapping a filesystem root keeps the separator");
        netpath::setSubstitutions({{"/SHOW", "/mnt/show"}});
        check(netpath::substitute("/show/a.exr") == "/show/a.exr", "Linux mapping prefixes remain case sensitive");
        check(netpath::getSubstitutions().size() == 1, "worker mapping snapshot");
        netpath::setSubstitutions({});
        check(netpath::substitute("/show/plate.exr") == "/show/plate.exr", "clearing mappings works");
        // Save As to the current autosave (including a lexical alias) must preserve
        // the newly written comp, while other obsolete recovery files are removed.
        namespace fs = std::filesystem;
        const auto dir = fs::temp_directory_path() / "welder-save-as-regression";
        fs::create_directories(dir);
        const auto destination = (dir / "current-autosave.weld").string();
        const auto other = (dir / "old-recovery.weld").string();
        const auto source = (dir / "shot.weld").string();
        const auto foreign = (dir / "other-shot.weld").string();
        const json recovery = {{"autosave_of", source}, {"nodes", json::array()}};
        std::string error;
        for (const auto& candidate : {destination, (dir / "." / "current-autosave.weld").string()}) {
            check(savefile::writeAtomic(destination, "old recovery", &error), "prepare old autosave");
            check(savefile::writeAtomic(other, recovery.dump(), &error), "prepare other autosave");
            const json saved = {{"nodes", json::array()}, {"artist_saved", true}};
            check(savefile::saveComp(destination, saved.dump(), {candidate, source}, {other, source}, &error), "Save As succeeds");
            check(fs::exists(destination), "Save As destination is not deleted by cleanup");
            std::ifstream file(destination);
            check(json::parse(file) == saved, "saved comp contains the new contents");
            check(!fs::exists(other), "unrelated obsolete autosave is cleaned up");
        }
        const auto unavailable = (dir / "absent" / "cannot-save.weld").string();
        check(savefile::writeAtomic(other, recovery.dump(), &error), "prepare recovery for failed Save As");
        check(!savefile::saveComp(unavailable, "new comp", {other, source}, {}, &error), "failed Save As reports failure");
        check(fs::exists(other), "failed Save As preserves recovery");
        const auto manual = json{{"nodes", json::array()}}.dump();
        check(savefile::writeAtomic(other, manual, &error), "prepare an artist comp at the recovery filename");
        const auto fallback = (dir / "fallback.weld").string();
        check(savefile::recoveryPath(other, fallback, source) == fallback, "use a fallback for an occupied template");
        check(!savefile::writeRecovery({other, source}, recovery.dump(), &error), "autosave cannot overwrite an artist comp");
        check(savefile::writeRecovery({fallback, source}, recovery.dump(), &error), "create fallback recovery");
        check(!savefile::writeRecovery({fallback, foreign}, recovery.dump(), &error), "another comp cannot overwrite this recovery");
        savefile::removeRecovery({other, source});
        check(fs::exists(other), "discard preserves an artist comp");
        check(savefile::saveComp(destination, manual, {other, source}, {other, destination}, &error), "save beside artist comp");
        check(fs::exists(other), "save cleanup preserves an artist comp");
        fs::remove(other);
        check(savefile::recoveryPath(other, fallback, source) == fallback, "recover fallback even when preferred name is free again");
        savefile::removeRecovery({fallback, source});
        fs::remove(destination);
        check(!ui::prefs::supported("monitor_ndi"), "unavailable NDI cannot appear functional");
        check(ui::prefs::supported("max_panels"), "supported panels controls enabled");
        auto colors = ui::prefs::defaults();
        colors["node_colors"] = json::array({{{"match","Color"},{"color",{1.,0.,0.,1.}}},
                                             {{"match","grade blur"},{"color",{0.,1.,0.,1.}}}});
        colors["node_other"] = {0.,0.,1.,1.};
        check(ui::prefs::nodeColor(colors,"Grade","Color") == json::array({0.,1.,0.,1.}), "type match wins over category and ignores case");
        check(ui::prefs::nodeColor(colors,"ColorCorrect","Color") == json::array({1.,0.,0.,1.}), "category color applies when no type rule matches");
        check(ui::prefs::nodeColor(colors,"Unlisted","Other") == json::array({0.,0.,1.,1.}), "All Others controls unmatched nodes");
        colors["node_autocolor"] = false;
        check(ui::prefs::nodeColor(colors,"Grade","Color") == json::array({0.,0.,1.,1.}), "autocolor off uses All Others");
        const auto bounded=ui::prefs::normalize({{"name_background",4},{"bbox_threshold",-1},{"curves_visible",-5}});
        check(bounded["name_background"]==1.,"name opacity is bounded");
        check(bounded["bbox_threshold"]==0.,"bbox warning threshold is bounded");
        check(bounded["curves_visible"]==1,"curve count stays positive");
        for (const char* setting : {"ui_highlight_text","animated_color","curve_selected","curve_part_selected","curve_unselected",
            "curve_timeline","curve_text","curve_shadow","curve_project","playhead_color","inout_color","node_input_selected",
            "output_arrow_length","name_background","overlay_color","elbow_color","pick_arrow_heads","pick_elbows","insert_near_middle",
            "deep_arrow","expression_arrows","link_arrows","bbox_warning","graph_highlight_running","node_gl"})
            check(ui::prefs::supported(setting),setting);
        check(!ui::prefs::supported("clone_arrows") && !ui::prefs::supported("clone_arrow"), "clone controls stay unavailable without a node-cloning implementation");
        std::printf("PASS: %d preferences validation, persistence and path-mapping checks\n", checks);
        return 0;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "FAIL: %s\n", e.what());
        return 1;
    }
}
