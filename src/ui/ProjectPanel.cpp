// Root settings: compact reference layout, with project-owned values and
// undoable edits.
#include "PanelKit.h"
#include "AudioPlayer.h"
#include "Panels.h"
#include "ScriptRunner.h"
#include "color/Color.h"
#include "imgui_internal.h"
#include "nodes/TextRender.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

namespace strata::ui {
const std::vector<NamedFormat> &namedFormats() {
    static const std::vector<NamedFormat> formats = {{"PC_Video", 640, 480, 1},
                                                     {"NTSC", 720, 486, .91},
                                                     {"PAL", 720, 576, 1.09},
                                                     {"NTSC_16:9", 720, 486, 1.21},
                                                     {"PAL_16:9", 720, 576, 1.46},
                                                     {"HD_720", 1280, 720, 1},
                                                     {"HD_1080", 1920, 1080, 1},
                                                     {"UHD_4K", 3840, 2160, 1},
                                                     {"1K_Super_35(full-ap)", 1024, 778, 1},
                                                     {"1K_Cinemascope", 914, 778, 2},
                                                     {"2K_Super_35(full-ap)", 2048, 1556, 1},
                                                     {"2K_Cinemascope", 1828, 1556, 2},
                                                     {"2K_DCP", 2048, 1080, 1},
                                                     {"4K_Super_35(full-ap)", 4096, 3112, 1},
                                                     {"4K_Cinemascope", 3656, 3112, 2},
                                                     {"4K_DCP", 4096, 2160, 1},
                                                     {"square_256", 256, 256, 1},
                                                     {"square_512", 512, 512, 1},
                                                     {"square_1K", 1024, 1024, 1},
                                                     {"square_2K", 2048, 2048, 1},
                                                     {"square_4K", 4096, 4096, 1},
                                                     {"2K_LatLong", 2048, 1024, 1},
                                                     {"4K_LatLong", 4096, 2048, 1},
                                                     {"6K_LatLong", 6144, 3072, 1},
                                                     {"8K_LatLong", 8192, 4096, 1},
                                                     {"2K_CubeMap", 2048, 1536, 1},
                                                     {"4K_CubeMap", 4096, 3072, 1},
                                                     {"6K_CubeMap", 6144, 4608, 1},
                                                     {"8K_CubeMap", 8192, 6144, 1}};
    return formats;
}
namespace {
void edit(App &app, std::function<void(Comp &)> fn) {
    app.checkpoint();
    app.edit(std::move(fn));
}
template <class T> T setting(const Comp &c, const char *key, T fallback) {
    auto it = c.project.settings.find(key);
    if (it == c.project.settings.end())
        return fallback;
    try {
        return it->get<T>();
    } catch (const json::exception &) {
        return fallback;
    }
}
void put(App &app, const char *key, json value) {
    edit(app, [key = std::string(key), value](Comp &c) { c.project.settings[key] = value; });
}
void tip(const char *text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("%s", text);
}
void row(const char *text) {
    ImGui::AlignTextToFramePadding();
    ImGui::SetCursorPosX(std::max(8.f, kit::labelWidth() - 6 - ImGui::CalcTextSize(text).x));
    ImGui::TextUnformatted(text);
    ImGui::SameLine(kit::labelWidth());
}
float remaining() { return std::max(20.f, ImGui::GetContentRegionAvail().x); }
std::map<ImGuiID, std::string> buffers;
bool field(const char *id, std::string current, float width, bool multiline = false, float height = 0) {
    auto &buffer = buffers[ImGui::GetID(id)];
    if (ImGui::GetActiveID() != ImGui::GetID(id))
        buffer = current;
    std::vector<char> text(std::max<size_t>(65536, buffer.size() + 1024), 0);
    std::memcpy(text.data(), buffer.data(), buffer.size());
    ImGui::SetNextItemWidth(width);
    if (multiline)
        ImGui::InputTextMultiline(id, text.data(), text.size(), ImVec2(width, height));
    else
        ImGui::InputText(id, text.data(), text.size());
    buffer = text.data();
    // Save works while typing: commit the active buffer before the global Save action.
    return ImGui::IsItemDeactivatedAfterEdit() ||
           (ImGui::IsItemActive() && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false));
}
std::string fieldValue(const char *id) { return buffers[ImGui::GetID(id)]; }
void stringSetting(App &app, const char *key, const char *label, float width = -1, bool multiline = false,
                   float height = 0) {
    row(label);
    const std::string id = std::string("##") + key;
    if (field(id.c_str(), setting(*app.comp, key, std::string()), width < 0 ? remaining() : width, multiline, height))
        put(app, key, fieldValue(id.c_str()));
}
void boolSetting(App &app, const char *key, const char *label, bool fallback = false) {
    bool value = setting(*app.comp, key, fallback);
    if (kit::checkbox(label, &value))
        put(app, key, value);
}
void section(const char *text) { ImGui::SeparatorText(text); }
bool folderButton(const char *id) {
    bool clicked = ImGui::Button(id, ImVec2(18, 20));
    auto p = ImGui::GetItemRectMin();
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled({p.x + 3, p.y + 6}, {p.x + 15, p.y + 16}, IM_COL32(12, 12, 12, 255));
    d->AddPolyline(
        std::array<ImVec2, 5>{
            {{p.x + 3, p.y + 7}, {p.x + 3, p.y + 4}, {p.x + 8, p.y + 4}, {p.x + 10, p.y + 6}, {p.x + 15, p.y + 6}}}
            .data(),
        5, IM_COL32(190, 190, 190, 255), 0, 1.f);
    return clicked;
}
void formatMenu(App &app) {
    static int requested = 0;
    static bool showEditor = false;
    auto &c = *app.comp;
    row("full size format");
    std::string preview = c.formatName + " " + std::to_string(c.format.width) + "x" + std::to_string(c.format.height);
    if (kit::beginCombo("##format", preview.c_str(), std::min(280.f, remaining() - 23),
                        ImGuiComboFlags_HeightLargest)) {
        auto choose = [&](const NamedFormat &f) {
            ImGui::PushID(f.name.c_str());
            if (preferenceSelectable(("##" + f.name).c_str(), f.name == c.formatName, 0, ImVec2(300, 18)))
                edit(app, [f](Comp &cc) {
                    cc.format.width = f.w;
                    cc.format.height = f.h;
                    cc.format.pixelAspect = f.par;
                    cc.formatName = f.name;
                });
            auto p = ImGui::GetItemRectMin();
            auto *d = ImGui::GetWindowDrawList();
            const bool selected=f.name==c.formatName;
            const ImU32 ink=selected || ImGui::IsItemHovered() ? preferenceColor("ui_highlight_text",IM_COL32(0,0,0,255)) : ImGui::GetColorU32(ImGuiCol_Text);
            d->AddRectFilled({p.x+3,p.y+4},{p.x+14,p.y+15},IM_COL32(57,57,57,255));
            d->AddRect({p.x+3,p.y+4},{p.x+14,p.y+15},IM_COL32(32,32,32,255));
            if(selected){d->AddLine({p.x+5,p.y+6},{p.x+12,p.y+13},IM_COL32(215,215,215,255),2.f);d->AddLine({p.x+5,p.y+13},{p.x+12,p.y+6},IM_COL32(215,215,215,255),2.f);}
            d->AddText({p.x + 22, p.y + 2}, ink, f.name.c_str());
            char dims[70];
            std::snprintf(dims, sizeof(dims), f.par == 1 ? "%dx%d" : "%dx%d %g", f.w, f.h, f.par);
            d->AddText({p.x + 215, p.y + 2}, ink, dims);
            ImGui::PopID();
        };
        for (const auto &f : namedFormats())
            choose(f);
        auto custom = setting(c, "formats", json::array());
        if (custom.is_array())
            for (const auto &f : custom) {
                if (!f.is_object())
                    continue;
                try {
                    choose({f.at("name").get<std::string>(), f.at("width").get<int>(), f.at("height").get<int>(),
                            f.value("par", 1.)});
                } catch (const json::exception &) {
                }
            }
        ImGui::Separator();
        if (preferenceSelectable("new")) {
            requested = 1;
            showEditor = true;
        }
        if (preferenceSelectable("edit")) {
            requested = 2;
            showEditor = true;
        }
        if (preferenceSelectable("delete")) {
            const auto name = c.formatName;
            edit(app, [name](Comp &cc) {
                auto &fs = cc.project.settings["formats"];
                if (fs.is_array())
                    fs.erase(std::remove_if(fs.begin(), fs.end(),
                                            [&](const json &f) {
                                                return f.is_object() && f.value("name", std::string()) == name;
                                            }),
                             fs.end());
            });
        }
        ImGui::EndCombo();
    }
    ImGui::SameLine(0, 3);
    if (ImGui::Button("=##format", ImVec2(18, 20))) {
        requested = 2;
        showEditor = true;
    }
    if (showEditor) {
        showEditor = false;
        ImGui::OpenPopup("Format");
    }
    if (ImGui::BeginPopup("Format")) {
        static char name[128];
        static int dimensions[2];
        static double par;
        if (ImGui::IsWindowAppearing()) {
            std::snprintf(name, sizeof(name), "%s", requested == 1 ? "custom" : c.formatName.c_str());
            dimensions[0] = c.format.width;
            dimensions[1] = c.format.height;
            par = c.format.pixelAspect;
        }
        ImGui::SetNextItemWidth(250);
        ImGui::InputText("name", name, sizeof(name));
        ImGui::SetNextItemWidth(250);
        ImGui::InputInt2("size", dimensions);
        ImGui::SetNextItemWidth(100);
        ImGui::InputDouble("pixel aspect", &par, 0, 0, "%g");
        ImGui::BeginDisabled(!name[0] || dimensions[0] < 1 || dimensions[1] < 1 || !std::isfinite(par) || par <= 0);
        if (ImGui::Button("OK")) {
            const NamedFormat f{name, dimensions[0], dimensions[1], par};
            edit(app, [f](Comp &cc) {
                auto &fs = cc.project.settings["formats"];
                if (!fs.is_array())
                    fs = json::array();
                fs.erase(std::remove_if(fs.begin(), fs.end(),
                                        [&](const json &item) {
                                            return item.is_object() && item.value("name", std::string()) == f.name;
                                        }),
                         fs.end());
                fs.push_back({{"name", f.name}, {"width", f.w}, {"height", f.h}, {"par", f.par}});
                cc.format.width = f.w;
                cc.format.height = f.h;
                cc.format.pixelAspect = f.par;
                cc.formatName = f.name;
            });
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button("Cancel"))
            ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}
void audioTab(App& app,UiState& ui) {
    auto& c=*app.comp;
    row("audio file");
    if(field("##audio",c.project.audioFile,remaining()-23)){auto v=fieldValue("##audio");edit(app,[v](Comp& cc){cc.project.audioFile=v;});}
    ImGui::SameLine(0,3);if(folderButton("##audiofile"))openFileDialog(ui,"Comp audio",false,{".wav",".aif",".aiff",".mp3",".flac",".mov",".mp4"},[&app](const std::string& file){edit(app,[file](Comp& cc){cc.project.audioFile=file;});});
    row("starts at frame");double start=c.project.audioStart;if(kit::valueField("##audioStart",&start,90,nullptr,false,1))edit(app,[start](Comp& cc){cc.project.audioStart=start;});
    row("gain dB");double gain=c.project.audioGainDb;if(kit::valueField("##audioGain",&gain,90,nullptr,false,.1,-60,24))edit(app,[gain](Comp& cc){cc.project.audioGainDb=gain;});
    kit::skipLabel();bool mute=c.project.audioMute;if(kit::checkbox("mute",&mute))edit(app,[mute](Comp& cc){cc.project.audioMute=mute;});
    tip("Comp audio is played with the Viewer, shown in the timeline and used by movie Writes without their own audio file.");
    if(!c.project.audioFile.empty()){
        kit::skipLabel();auto& player=audioPlayer();const auto error=player.error();
        if(player.loading())ImGui::TextDisabled("reading...");
        else if(!error.empty())ImGui::TextWrapped("%s",error.c_str());
        else if(auto track=player.track()){const double seconds=track->audio->seconds();ImGui::TextDisabled("%d:%05.2f, %.0f frames at %g fps",(int)(seconds/60),std::fmod(seconds,60.),seconds*c.fps,c.fps);}
    }
}
void root(App &app, UiState &ui, float height) {
    auto &c = *app.comp;
    row("name");
    if (field("##name", c.project.name.empty() ? c.scriptPath : c.project.name, remaining() - 23)) {
        auto v = fieldValue("##name");
        edit(app, [v](Comp &cc) { cc.project.name = v; });
    }
    ImGui::SameLine(0, 3);
    if (folderButton("##script"))
        openFileDialog(ui, "Project name", false, {".weld", ".nk"},
                       [&app](const std::string &v) { edit(app, [v](Comp &cc) { cc.project.name = v; }); });
    row("project directory");
    if (field("##directory", c.project.projectDir, std::max(30.f, remaining() - 124))) {
        auto v = fieldValue("##directory");
        edit(app, [v](Comp &cc) { cc.project.projectDir = v; });
    }
    ImGui::SameLine(0, 3);
    if (folderButton("##dir"))
        openFolderDialog(ui, "Project directory",
                         [&app](const std::string &v) { edit(app, [v](Comp &cc) { cc.project.projectDir = v; }); });
    ImGui::SameLine(0, 3);
    if (ImGui::Button("Script Directory", ImVec2(100, 20)))
        edit(app, [](Comp &cc) {
            cc.project.projectDir = cc.scriptPath.empty()
                                        ? cc.baseDir.generic_string()
                                        : std::filesystem::path(cc.scriptPath).parent_path().generic_string();
        });
    stringSetting(app, "comment", "comment", -1, true, std::max(100.f, height - 350));
    ImGui::Dummy(ImVec2(0, 58));
    kit::skipLabel();
    boolSetting(app, "lock_connections", "lock all connections");
    row("frame range");
    double first = c.firstFrame, last = c.lastFrame;
    bool changed = kit::valueField("##first", &first, 73, nullptr, true, 1);
    ImGui::SameLine(0, 3);
    changed = kit::valueField("##last", &last, 73, nullptr, true, 1) || changed;
    if (changed && last >= first)
        edit(app, [first, last](Comp &cc) {
            cc.firstFrame = first;
            cc.lastFrame = last;
        });
    ImGui::SameLine(0, 3);
    bool lock = c.project.lockRange;
    if (kit::checkbox("lock range", &lock))
        edit(app, [lock](Comp &cc) { cc.project.lockRange = lock; });
    row("fps");
    double fps = c.fps;
    changed = kit::valueField("##fps", &fps, 73, nullptr, false, .1, .001, 1000, 1);
    ImGui::SameLine(0, 3);
    changed = kit::tickSlider("##fpsslider", &fps, 0, 24, remaining()) || changed;
    if (changed && fps > 0)
        edit(app, [fps](Comp &cc) { cc.fps = fps; });
    formatMenu(app);
    row("proxy mode");
    bool proxy = c.project.proxyMode;
    if (kit::checkbox("##proxy", &proxy))
        edit(app, [proxy](Comp &cc) { cc.project.proxyMode = proxy; });
    ImGui::SameLine(0, 3);
    if (kit::beginCombo("##proxymode", "scale", 70)) {
        preferenceSelectable("scale", true);
        ImGui::BeginDisabled();
        preferenceSelectable("format");
        ImGui::EndDisabled();
        tip("Separate proxy formats are not supported by this renderer.");
        ImGui::EndCombo();
    }
    row("proxy scale");
    double scale = c.project.proxyScale;
    changed = kit::valueField("##scale", &scale, 73, nullptr, false, .01, .01, 1);
    ImGui::SameLine(0, 3);
    changed = kit::tickSlider("##scaleslider", &scale, 0, 1, remaining() - 20) || changed;
    if (changed)
        edit(app, [scale](Comp &cc) { cc.project.proxyScale = std::clamp(scale, .01, 1.); });
    ImGui::SameLine(0, 2);
    ImGui::Button("2", ImVec2(18, 20));
    tip("Two-dimensional scale");
    row("read proxy files");
    ImGui::BeginDisabled();
    if (kit::beginCombo("##readproxy", "if larger", 85))
        ImGui::EndCombo();
    ImGui::EndDisabled();
    tip("Read nodes use their proxy files below full resolution. Size-dependent "
        "proxy selection is not yet available.");
    kit::skipLabel();
    ImGui::BeginDisabled();
    bool live = false;
    kit::checkbox("is live group", &live);
    ImGui::EndDisabled();
    tip("Live Groups are not supported by Welder.");
    row("render mode");
    if (kit::beginCombo("##rendermode", "classic", 85)) {
        preferenceSelectable("classic", true);
        ImGui::EndCombo();
    }
}
void spacesCombo(App &app, const char *label, const char *id, const std::string &current,
                 std::function<void(Comp &, const std::string &)> setter, float width = 0) {
    row(label);
    const auto config=color::configOf(app.comp.get());
    std::vector<std::pair<std::string,std::string>> roles;
    if(color::haveOCIO() && config!="nuke-default")for(const char* role:{"color_picking","color_timing","compositing_linear","compositing_log","data","default","matte_paint","reference","rendering","scene_linear","texture_paint"}) {
        const auto actual=color::canonical(config,role);if(!actual.empty())roles.emplace_back(role,std::string(role)+" ("+actual+")");
    }
    std::string preview=current;for(const auto& role:roles)if(role.first==current)preview=role.second;
    if(kit::beginCombo(id,preview.c_str(),width?std::min(width,remaining()):remaining(),ImGuiComboFlags_HeightLargest)) {
        for(const auto& role:roles)if(preferenceSelectable(role.second.c_str(),role.first==current))edit(app,[setter,value=role.first](Comp& cc){setter(cc,value);});
        const bool submenu=!roles.empty();
        if(!submenu || ImGui::BeginMenu("Colorspaces")) {
            for(const auto& space:color::spaces(config))if(preferenceSelectable(space.name.c_str(),space.name==current))edit(app,[setter,value=space.name](Comp& cc){setter(cc,value);});
            if(submenu)ImGui::EndMenu();
        }
        ImGui::EndCombo();
    }
}
void graph(App &app, float height) {
    auto &c = *app.comp;
    static std::string selected;
    auto spaces = color::spaces(color::configOf(&c));
    ImGui::BeginChild("##lutnames", ImVec2(100, height), ImGuiChildFlags_Borders);
    for (const auto &space : spaces)
        if (preferenceSelectable(space.name.c_str(), space.name == selected)) {
            selected = space.name;
        }
    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY(), height - 27));
    if (ImGui::SmallButton("reset"))
        selected.clear();
    ImGui::EndChild();
    ImGui::SameLine(0, 7);
    ImVec2 p = ImGui::GetCursorScreenPos(), size{remaining(), height};
    ImGui::InvisibleButton("##lutgraph", size);
    auto *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, {p.x + size.x, p.y + size.y}, IM_COL32(10, 12, 10, 255));
    float left = p.x + 22, right = p.x + size.x - 16, top = p.y + 18, bottom = p.y + size.y - 22;
    for (int i = 0; i <= 20; ++i) {
        float x = left + (right - left) * i / 20.f, y = bottom - (bottom - top) * i / 20.f;
        ImU32 col = i % 2 ? IM_COL32(25, 43, 25, 255) : IM_COL32(43, 69, 36, 255);
        d->AddLine({x, top}, {x, bottom}, col);
        d->AddLine({left, y}, {right, y}, col);
        if (i % 2 == 0) {
            char text[12];
            std::snprintf(text, sizeof(text), "%g", i / 20.);
            d->AddText({x - 3, bottom + 4}, IM_COL32(85, 148, 65, 255), text);
            d->AddText({p.x + 1, y - 6}, IM_COL32(85, 148, 65, 255), text);
        }
    }
    d->AddLine({left, top}, {left, bottom}, IM_COL32(90, 160, 75, 255));
    d->AddLine({left, bottom}, {right, bottom}, IM_COL32(90, 160, 75, 255));
    if (!selected.empty()) {
        std::string error;
        auto transform = color::convert(color::configOf(&c), selected, color::workingOf(&c), &error);
        if (transform)
            for (int channel = 0; channel < 3; ++channel) {
                ImVec2 previous{};
                for (int i = 0; i <= 256; ++i) {
                    float rgb[3] = {i / 256.f, i / 256.f, i / 256.f};
                    transform->apply(rgb, 1, 3);
                    ImVec2 point{left + (right - left) * i / 256.f,
                                 bottom - (bottom - top) * std::clamp(rgb[channel], 0.f, 1.f)};
                    if (i)
                        d->AddLine(previous, point,
                                   channel == 0   ? IM_COL32(200, 120, 120, 255)
                                   : channel == 1 ? IM_COL32(150, 200, 150, 255)
                                                  : IM_COL32(150, 150, 220, 255));
                    previous = point;
                }
            }
    }
}
struct LocalConfig {std::string name,path;};
std::vector<LocalConfig> localConfigs(const App& app) {
    std::vector<LocalConfig> result;std::set<std::string> seen;
    const auto roots=app.preferences.value("ocio_config_paths",json::array());
    if(!roots.is_array())return result;
    for(const auto& root:roots)if(root.is_string()) {
        std::error_code ec;size_t count=0;
        for(auto it=std::filesystem::directory_iterator(root.get<std::string>(),std::filesystem::directory_options::skip_permission_denied,ec);
            !ec && it!=std::filesystem::directory_iterator();it.increment(ec)) {
            if(++count>1024)break;
            auto path=it->path();std::error_code itemError;
            if(it->is_directory(itemError))path/="config.ocio";
            if(path.extension()!=".ocio" || !std::filesystem::is_regular_file(path,itemError))continue;
            const auto file=path.generic_string();
            if(seen.insert(file).second)result.push_back({path.stem()=="config"?path.parent_path().filename().string():path.stem().string(),file});
        }
    }
    std::sort(result.begin(),result.end(),[](const LocalConfig& a,const LocalConfig& b){return a.name<b.name;});return result;
}
void chooseConfig(App& app,const std::string& path){
    const auto error=color::configError(path);if(!error.empty()){app.message(error);return;}
    edit(app,[path](Comp& cc){color::selectProjectConfig(cc,path);});
}
void colorTab(App &app, UiState &ui, float height) {
    auto &c = *app.comp;
    const std::string cfg = color::configOf(&c);
    row("color management");
    const bool ocio = color::haveOCIO() && setting(c, "color_management", std::string("OCIO")) == "OCIO";
    if (kit::beginCombo("##management", ocio ? "OCIO" : "Nuke", 65)) {
        if (preferenceSelectable("Nuke", !ocio))
            put(app, "color_management", "Nuke");
        ImGui::BeginDisabled(!color::haveOCIO());
        if (preferenceSelectable("OCIO", ocio))chooseConfig(app,c.project.ocioConfig.empty()?color::kDefaultConfig:c.project.ocioConfig);
        ImGui::EndDisabled();
        if(!color::haveOCIO())tip("This build does not include OpenColorIO. Native linear, sRGB, Rec.709, Cineon and gamma transforms are available.");
        else tip("Use OpenColorIO for ACES configs, custom color spaces and managed display transforms.");
        ImGui::EndCombo();
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    row("OCIO config");
    ImGui::BeginDisabled(!color::haveOCIO());
    const auto local=localConfigs(app);
    std::string configLabel=c.project.ocioConfig;bool registeredConfig=false;
    for(const auto& entry:local)if(std::filesystem::path(entry.path)==std::filesystem::path(c.project.ocioConfig)){configLabel=entry.name;registeredConfig=true;}
    if (kit::beginCombo("##config", ocio ? configLabel.c_str() : "nuke-default", remaining() - 96)) {
        if(ImGui::BeginMenu("ACES")) {
            for(const auto& entry:local)if(entry.name!="nuke-default" && preferenceSelectable(entry.name.c_str(),std::filesystem::path(entry.path)==std::filesystem::path(c.project.ocioConfig)))chooseConfig(app,entry.path);
            if(!local.empty())ImGui::Separator();
            if(ImGui::BeginMenu("Built-in configs")){
                for(const auto& config:color::builtinConfigs())if(preferenceSelectable(config.label.c_str(),c.project.ocioConfig==config.uri))chooseConfig(app,config.uri);
                ImGui::EndMenu();
            }
            ImGui::EndMenu();
        }
        auto native=std::find_if(local.begin(),local.end(),[](const LocalConfig& item){return item.name=="nuke-default";});
        if(preferenceSelectable("nuke-default",native!=local.end()?std::filesystem::path(native->path)==std::filesystem::path(c.project.ocioConfig):!ocio)){
            if(native!=local.end())chooseConfig(app,native->path);else put(app,"color_management","Nuke");
        }
        if(preferenceSelectable("custom"))openFileDialog(ui,"OCIO config",false,{".ocio"},[&app](const std::string& path){chooseConfig(app,path);});
        ImGui::Separator();
        if(preferenceSelectable("Add config folder..."))openFolderDialog(ui,"OCIO config folder",[&app](const std::string& path){
            auto& roots=app.preferences["ocio_config_paths"];if(!roots.is_array())roots=json::array();
            if(std::find(roots.begin(),roots.end(),json(path))==roots.end())roots.push_back(path);app.saveSettings();
        });
        ImGui::EndCombo();
    }
    ImGui::SameLine(0, 3);
    if (ImGui::Button("Reload Config", ImVec2(92, 20))) {
        color::reloadConfig(cfg);
        edit(app, [](Comp &cc) {
            for (auto &node : cc.nodes)
                if (node->type == "Read")
                    node->paramsChanged();
        });
        app.clearCaches();
    }
    ImGui::EndDisabled();
    row("custom OCIO config");
    ImGui::BeginDisabled(!color::haveOCIO());
    if (field("##customcfg", registeredConfig || c.project.ocioConfig.rfind("ocio://", 0) == 0 ? "" : c.project.ocioConfig,
              remaining() - 23)) {
        auto v = fieldValue("##customcfg");
        chooseConfig(app,v);
    }
    ImGui::SameLine(0, 3);
    if (folderButton("##cfgfile"))
        openFileDialog(ui, "OCIO config", false, {".ocio"},
                       [&app](const std::string &v) { chooseConfig(app,v); });
    ImGui::EndDisabled();
    const auto version=color::configVersion(cfg);
    ImGui::TextUnformatted(ocio ? ("OCIO config Version v"+version).c_str() : "Native color transforms");
    if (ocio) {
        const auto err = color::configError(cfg);
        if (!err.empty())
            ImGui::TextWrapped("%s", err.c_str());
    }
    section("default LUT settings");
    spacesCombo(app, "working space", "##working", c.project.workingSpace,
                [](Comp &cc, const std::string &v) { cc.project.workingSpace = v; });
    spacesCombo(
        app, "Thumbnails", "##thumb", setting(c, "thumbnail_space", std::string(color::kSrgbTexture)),
        [](Comp &cc, const std::string &v) { cc.project.settings["thumbnail_space"] = v; }, 230);
    row("Monitor Out");
    ImGui::BeginDisabled();
    if (kit::beginCombo("##monitor", "sRGB", 230))
        ImGui::EndCombo();
    ImGui::EndDisabled();
    tip("External monitor output is not available in this build.");
    spacesCombo(app, "8-bit files", "##eight", c.project.integerSpace,
                [](Comp &cc, const std::string &v) { cc.project.integerSpace = v; });
    for (auto pair : {std::pair<const char *, const char *>{"16-bit files", "integer16_space"},
                      {"log files", "log_space"},
                      {"float files", "float_space"}}) {
        std::string fallback = std::string(pair.second) == "log_space"     ? "Cineon"
                               : std::string(pair.second) == "float_space" ? c.project.workingSpace
                                                                           : c.project.integerSpace;
        spacesCombo(app, pair.first, pair.second, setting(c, pair.second, fallback),
                    [key = std::string(pair.second)](Comp &cc, const std::string &v) { cc.project.settings[key] = v; });
    }
    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    graph(app, std::max(180.f, height - 335));
}
json viewList(const Comp &c) {
    auto views = setting(c, "views", json::array());
    json valid = json::array();
    if (views.is_array())
        for (const auto &v : views)
            if (v.is_object() && v.contains("name") && v["name"].is_string() && !v["name"].get<std::string>().empty())
                valid.push_back(v);
    if (valid.empty())
        valid.push_back({{"name", "main"}, {"color", {1., 1., 1.}}});
    return valid;
}
void viewsTab(App &app, float height) {
    auto &c = *app.comp;
    auto views = viewList(c);
    static int selected = 0;
    selected = std::clamp(selected, 0, (int)views.size() - 1);
    ImGui::TextUnformatted("views");
    ImGui::SameLine(52);
    if (ImGui::Button("+", ImVec2(29, 25))) {
        int suffix = 1;
        std::string name;
        do {
            name = "view" + std::to_string(suffix++);
        } while (std::any_of(views.begin(), views.end(), [&](const json &v) { return v["name"] == name; }));
        views.push_back({{"name", name}, {"color", {1., 1., 1.}}});
        put(app, "views", views);
        selected = (int)views.size() - 1;
    }
    ImGui::SameLine(0, 6);
    ImGui::BeginDisabled(views.size() < 2);
    if (ImGui::Button("-", ImVec2(29, 25))) {
        const std::string name = views[selected]["name"];
        views.erase(views.begin() + selected);
        put(app, "views", views);
        if (setting(c, "hero_view", std::string("main")) == name)
            put(app, "hero_view", views[0]["name"]);
    }
    ImGui::EndDisabled();
    ImGui::SameLine(std::max(140.f, ImGui::GetWindowContentRegionMax().x - 76));
    ImGui::BeginDisabled(selected == 0);
    if (ImGui::ArrowButton("##up", ImGuiDir_Up)) {
        std::swap(views[selected], views[selected - 1]);
        --selected;
        put(app, "views", views);
    }
    ImGui::EndDisabled();
    ImGui::SameLine(0, 6);
    ImGui::BeginDisabled(selected + 1 == (int)views.size());
    if (ImGui::ArrowButton("##down", ImGuiDir_Down)) {
        std::swap(views[selected], views[selected + 1]);
        ++selected;
        put(app, "views", views);
    }
    ImGui::EndDisabled();
    ImGui::SetCursorPosX(52);
    ImGui::BeginChild("##views", ImVec2(remaining(), std::max(150.f, height - 148)), ImGuiChildFlags_Borders);
    if (ImGui::BeginTable("##viewtable", 2,
                          ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("View", ImGuiTableColumnFlags_WidthFixed, 72);
        ImGui::TableSetupColumn("Colour");
        ImGui::TableHeadersRow();
        for (int i = 0; i < (int)views.size(); ++i) {
            ImGui::PushID(i);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (preferenceSelectable(views[i]["name"].get<std::string>().c_str(), i == selected,
                                     ImGuiSelectableFlags_AllowDoubleClick)) {
                selected = i;
                if (ImGui::IsMouseDoubleClicked(0))
                    ImGui::OpenPopup("Rename view");
            }
            if (ImGui::BeginPopup("Rename view")) {
                const auto current = views[i]["name"].get<std::string>();
                if (field("##rename", current, 170)) {
                    auto name = fieldValue("##rename");
                    if (!name.empty() &&
                        std::none_of(views.begin(), views.end(), [&](const json &v) { return v["name"] == name; })) {
                        views[i]["name"] = name;
                        put(app, "views", views);
                        if (setting(c, "hero_view", std::string("main")) == current)
                            put(app, "hero_view", name);
                    }
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndPopup();
            }
            ImGui::TableNextColumn();
            float color[3] = {1, 1, 1};
            if (views[i].contains("color") && views[i]["color"].is_array() && views[i]["color"].size() == 3)
                for (int k = 0; k < 3; ++k)
                    if (views[i]["color"][k].is_number())
                        color[k] = views[i]["color"][k].get<float>();
            if (ImGui::ColorButton("##color", ImVec4(color[0], color[1], color[2], 1), ImGuiColorEditFlags_NoTooltip,
                                   ImVec2(remaining(), 10)))
                ImGui::OpenPopup("View color");
            if (ImGui::BeginPopup("View color")) {
                if (ImGui::ColorPicker3("##picker", color)) {
                    views[i]["color"] = {color[0], color[1], color[2]};
                    put(app, "views", views);
                }
                ImGui::EndPopup();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    ImGui::EndChild();
    row("hero");
    const auto hero = setting(c, "hero_view", std::string("main"));
    if (kit::beginCombo("##hero", hero.c_str(), 90)) {
        for (const auto &v : views) {
            auto name = v["name"].get<std::string>();
            if (preferenceSelectable(name.c_str(), name == hero))
                put(app, "hero_view", name);
        }
        ImGui::EndCombo();
    }
    tip("View used to resolve %V (full name) and %v (initial) in file paths.");
    kit::skipLabel();
    if (ImGui::Button("Set up views for stereo")) {
        put(app, "views",
            json::array({{{"name", "left"}, {"color", {1., 0., 0.}}}, {{"name", "right"}, {"color", {0., 1., 1.}}}}));
        put(app, "hero_view", "left");
    }
    kit::skipLabel();
    ImGui::BeginDisabled();
    bool buttons = true;
    kit::checkbox("View selection uses buttons?", &buttons);
    ImGui::SameLine();
    bool colors = false;
    kit::checkbox("Use colors in UI?", &colors);
    ImGui::EndDisabled();
    tip("Per-view Viewer buttons are not yet available. Hero view selection and "
        "filename tokens work above.");
}
} // namespace
void drawProjectPanel(App &app, UiState &ui, bool *keepOpen) {
    ImGui::PushID("project");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(3, 3));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(3, 2));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 0);
    ImVec4 base = ImGui::GetStyleColorVec4(ImGuiCol_FrameBg);
    if (std::fabs(base.x - .157f) < .005f && std::fabs(base.y - .157f) < .005f && std::fabs(base.z - .157f) < .005f)
        base = ImVec4(.22f, .22f, .22f, 1);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, base);
    const bool reference = kit::setReferenceFields(true);
    const float labels = kit::setLabelWidth(112);
    static bool expanded = true;
    if (ImGui::ArrowButton("##collapse", expanded ? ImGuiDir_Down : ImGuiDir_Right))
        expanded = !expanded;
    ImGui::SameLine(0, 0);
    if (ImGui::Button("##tools", ImVec2(23, 20)))
        ImGui::OpenPopup("Project tools");
    {
        auto p = ImGui::GetItemRectMin();
        auto *d = ImGui::GetWindowDrawList();
        auto ink = ImGui::GetColorU32(ImGuiCol_Text);
        d->AddLine({p.x + 8, p.y + 16}, {p.x + 14, p.y + 7}, ink, 3.f);
        d->AddCircle({p.x + 15, p.y + 6}, 4, ink, 12, 2.f);
    }
    if (ImGui::BeginPopup("Project tools")) {
        if (ImGui::MenuItem("Clear render caches"))
            app.clearCaches();
        ImGui::EndPopup();
    }
    ImGui::SameLine(0, 0);
    ImGui::Button("##title", ImVec2(std::max(50.f, remaining() - 86), 20));
    {
        auto p = ImGui::GetItemRectMin();
        ImGui::GetWindowDrawList()->AddText({p.x + 5, p.y + 3}, ImGui::GetColorU32(ImGuiCol_Text), "Project Settings");
    }
    auto history = [&](const char *id, bool forward, bool enabled) {
        ImGui::SameLine(0, 0);
        ImGui::BeginDisabled(!enabled);
        bool hit = ImGui::Button(id, ImVec2(21, 20));
        auto p = ImGui::GetItemRectMin();
        auto *d = ImGui::GetWindowDrawList();
        auto ink = ImGui::GetColorU32(ImGuiCol_Text);
        float sign = forward ? -1.f : 1.f, x = p.x + (forward ? 15.f : 6.f);
        d->AddBezierCubic({x, p.y + 9}, {x + 5 * sign, p.y + 3}, {x + 10 * sign, p.y + 8}, {x + 10 * sign, p.y + 13},
                          ink, 1.5f);
        d->AddTriangleFilled({x, p.y + 6}, {x, p.y + 12}, {x + 4 * sign, p.y + 10}, ink);
        ImGui::EndDisabled();
        return hit;
    };
    if (history("##undo", false, app.canUndo()))
        app.undo();
    tip("Undo");
    if (history("##redo", true, app.canRedo()))
        app.redo();
    tip("Redo");
    ImGui::SameLine(0, 0);
    if (ImGui::Button("?", ImVec2(21, 20)))
        ImGui::OpenPopup("Project help");
    if (ImGui::BeginPopup("Project help")) {
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 330);
        ImGui::TextUnformatted("Project settings are saved in the composition and support Undo. "
                               "Double-click a view to rename it. The hero view resolves %V and %v in "
                               "filenames. Right-click a Python field to run its saved script "
                               "explicitly. Disabled controls require features unavailable in this "
                               "build.");
        ImGui::PopTextWrapPos();
        ImGui::EndPopup();
    }
    ImGui::SameLine(0, 0);
    if (ImGui::Button("x##close", ImVec2(20, 20)) && keepOpen)
        *keepOpen = false;
    static float panelHeight = 790;
    const float start = ImGui::GetCursorPosY();
    if (expanded) {
        ImGui::BeginChild("##projectbody", ImVec2(0, panelHeight), ImGuiChildFlags_Borders);
        if (ImGui::BeginTabBar("##projecttabs", ImGuiTabBarFlags_NoTooltip)) {
            const char *forced = std::getenv("STRATA_TEST_PROJECT_TAB");
            for (const char *tab : {"Root", "Color", "Views", "Python", "Font", "User", "Audio"}) {
                ImGuiTabItemFlags flags = forced && std::strcmp(forced, tab) == 0 ? ImGuiTabItemFlags_SetSelected : 0;
                ImGui::SetNextItemWidth(ImGui::CalcTextSize(tab).x + 24);
                if (ImGui::BeginTabItem(tab, nullptr, flags)) {
                    const float height = panelHeight - 35;
                    if (std::strcmp(tab, "Audio") == 0)audioTab(app,ui);
                    if (std::strcmp(tab, "Root") == 0)
                        root(app, ui, height);
                    if (std::strcmp(tab, "Color") == 0) {
                        kit::setLabelWidth(139);
                        colorTab(app, ui, height);
                        kit::setLabelWidth(112);
                    }
                    if (std::strcmp(tab, "Views") == 0) {
                        kit::setLabelWidth(44);
                        viewsTab(app, height);
                        kit::setLabelWidth(112);
                    }
                    if (std::strcmp(tab, "Python") == 0) {
                        kit::setLabelWidth(93);
                        for (auto key : {"onScriptLoad", "onScriptSave", "onScriptClose"}) {
                            stringSetting(app, key, key);
                            auto code = setting(*app.comp, key, std::string());
                            if (!code.empty() && ImGui::BeginPopupContextItem(key)) {
                                ImGui::TextDisabled("Saved script; automatic execution is disabled.");
                                if (ImGui::MenuItem("Run now"))
                                    ScriptRunner::instance().runCode(app, code, key);
                                ImGui::EndPopup();
                            }
                        }
                        kit::setLabelWidth(112);
                    }
                    if (std::strcmp(tab, "Font") == 0) {
                        stringSetting(app, "font_path", "project font path",
                                      std::max(30.f, ImGui::GetContentRegionAvail().x - 127));
                        ImGui::SameLine(0, 3);
                        if (folderButton("##fontfolder"))
                            openFolderDialog(ui, "Project fonts", [&app](const std::string &v) {
                                put(app, "font_path", v);
                                text::rescanProjectFonts();
                            });
                        kit::skipLabel();
                        boolSetting(app, "system_fonts", "include system fonts", true);
                        kit::skipLabel();
                        if (ImGui::Button("Rescan font paths")) {
                            text::rescanProjectFonts();
                            edit(app, [](Comp &c) {
                                for (auto &n : c.nodes)
                                    if (n->type == "Text" || n->type == "LayerContactSheet")
                                        n->paramsChanged();
                            });
                        }
                    }
                    if (std::strcmp(tab, "User") == 0) {
                        kit::skipLabel();
                        boolSetting(app, "exr_approved", "Shot approved for EXR");
                        stringSetting(app, "review_status", "Review status");
                    }
                    ImGui::EndTabItem();
                }
            }
            ImGui::EndTabBar();
        }
        ImGui::EndChild();
        // A small lower-edge handle adjusts the panel, bounded by its content.
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::InvisibleButton("##resize", ImVec2(remaining(), 7));
        if (ImGui::IsItemHovered() || ImGui::IsItemActive())
            ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
        if (ImGui::IsItemActive())
            panelHeight = std::clamp(panelHeight + ImGui::GetIO().MouseDelta.y, 430.f, 1800.f);
        auto *d = ImGui::GetWindowDrawList();
        for (int i = 0; i < 3; ++i)
            d->AddLine({p.x + remaining() - 4 - i * 3, p.y + 6}, {p.x + remaining(), p.y + 2 - i * 2},
                       IM_COL32(120, 120, 120, 255));
    }
    (void)start;
    kit::setLabelWidth(labels);
    kit::setReferenceFields(reference);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(3);
    ImGui::PopID();
}
} // namespace strata::ui
