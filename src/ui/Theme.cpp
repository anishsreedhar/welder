// Themes: the ImGui style plus the colours Welder draws by hand (node graph canvas and tiles,
// viewer surround, cards, toolbar icons). Four palettes; Graphite is the default.
//   graphite  neutral greys, amber accent (the classic look, refined)
//   forge     warm charcoal, molten orange accent
//   midnight  cool blue-black, teal accent
//   neutral   true mid grey, quiet blue accent (colour-critical work)
#include <cstdlib>
#include <array>
#include <filesystem>
#include <fstream>
#include <limits>
#include <cstring>

#include "Panels.h"
#include "PreferenceSettings.h"
#include "imgui_internal.h"
#include "SystemFonts.h"
#include "FontRendering.h"

namespace strata::ui {

ThemeColors& theme() {
    static ThemeColors t;
    return t;
}

static ImFont *gBaseRegular=nullptr,*gBaseMedium=nullptr;
static std::map<std::string, std::array<ImFont*,4>> gLabelFonts;
static std::vector<std::string> gLabelFamilies = {"Roboto"};
static std::map<std::string, std::array<SystemFontFace,4>> gLabelFaces;
static std::set<std::pair<std::string,int>> gLabelRequested, gLabelFailed;
static std::map<std::pair<std::filesystem::path,int>, ImFont*> gLoadedLabelFaces;
void loadNodeLabelFonts() {
    gBaseRegular=theme().regular;gBaseMedium=theme().medium;
    gLabelFonts.clear(); gLabelFamilies={"Roboto"};
    gLabelFaces.clear(); gLabelRequested.clear(); gLabelFailed.clear(); gLoadedLabelFaces.clear();
    for (auto& family : systemFontFamilies()) {
        gLabelFaces[family.name] = std::move(family.faces);
        gLabelFamilies.push_back(std::move(family.name));
    }
}
void prepareNodeLabelFonts() {
    // Add faces between frames, when the font atlas is unlocked. Loading only
    // used faces keeps large system font collections from slowing startup.
    auto requests = std::move(gLabelRequested); gLabelRequested.clear();
    for (const auto& request : requests) {
        const auto& face = gLabelFaces.at(request.first)[request.second];
        const auto cacheKey = std::make_pair(face.path, face.index);
        if (auto loaded = gLoadedLabelFaces.find(cacheKey); loaded != gLoadedLabelFaces.end()) {
            gLabelFonts[request.first][request.second] = loaded->second;
            continue;
        }
        std::ifstream file(face.path, std::ios::binary | std::ios::ate);
        const auto length = file ? file.tellg() : std::streampos(-1);
        if (length <= 0 || length > std::numeric_limits<int>::max()) { gLabelFailed.insert(request); continue; }
        std::vector<unsigned char> bytes((size_t)length);
        file.seekg(0); file.read(reinterpret_cast<char*>(bytes.data()), (std::streamsize)length);
        if (!file || !systemFontDataSupported(bytes, face.index)) { gLabelFailed.insert(request); continue; }
        void* data = IM_ALLOC(bytes.size()); std::memcpy(data, bytes.data(), bytes.size());
        ImFontConfig config=crispFontConfig(); config.FontNo = face.index;
        std::snprintf(config.Name, sizeof config.Name, "%s", request.first.c_str());
        ImFont* font = ImGui::GetIO().Fonts->AddFontFromMemoryTTF(data, (int)bytes.size(), 14, &config);
        if (font) {
            if (face.symbol) for (int code : systemFontSymbolRemaps(bytes, face.index)) font->AddRemapCodepoint((ImWchar)code, (ImWchar)(code + 0xf000));
            gLoadedLabelFaces[cacheKey] = font; gLabelFonts[request.first][request.second] = font;
        }
        else { IM_FREE(data); gLabelFailed.insert(request); }
    }
}
const std::vector<std::string>& nodeLabelFamilies(){return gLabelFamilies;}
ImFont* preferenceFont(const std::string& family,int style) {
    style=std::clamp(style,0,3);auto i=gLabelFonts.find(family);
    if(i!=gLabelFonts.end() && i->second[style])return i->second[style];
    if(gLabelFaces.count(family) && !gLabelFailed.count({family,style}))gLabelRequested.insert({family,style});
    return (style & 1) && gBaseMedium ? gBaseMedium : gBaseRegular;
}
ImU32 preferenceColor(const char* key,ImU32 fallback) {
    const auto& p=prefs::runtime();auto i=p.find(key);if(i==p.end()||!i->is_array()||i->size()!=4)return fallback;
    return ImGui::ColorConvertFloat4ToU32(ImVec4((*i)[0],(*i)[1],(*i)[2],(*i)[3]));
}
bool preferenceSelectable(const char* label,bool selected,ImGuiSelectableFlags flags,const ImVec2& size) {
    const auto p=ImGui::GetCursorScreenPos();
    const auto extent=ImVec2(size.x>0?size.x:ImGui::GetContentRegionAvail().x,size.y>0?size.y:ImGui::GetTextLineHeightWithSpacing());
    const bool hot=!(flags & ImGuiSelectableFlags_Disabled) && (selected || (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p,ImVec2(p.x+extent.x,p.y+extent.y))));
    if (hot) ImGui::PushStyleColor(ImGuiCol_Text,preferenceColor("ui_highlight_text",IM_COL32(0,0,0,255)));
    const bool hit=ImGui::Selectable(label,selected,flags,size);
    if (hot) ImGui::PopStyleColor();
    return hit;
}
bool preferenceSelectable(const char* label,bool* selected,ImGuiSelectableFlags flags,const ImVec2& size) {
    const bool hit=preferenceSelectable(label,*selected,flags,size);
    if (hit) *selected=!*selected;
    return hit;
}
void applyPreferenceTheme(const App& app) {
    const auto& p=app.preferences;if(p.empty())return;auto& c=ImGui::GetStyle().Colors;
    auto set=[&](ImGuiCol id,const char* key){c[id]=ImGui::ColorConvertU32ToFloat4(preferenceColor(key,ImGui::ColorConvertFloat4ToU32(c[id])));};
    for (auto id : {ImGuiCol_WindowBg, ImGuiCol_ChildBg, ImGuiCol_DockingEmptyBg}) set(id,"ui_background");
    for (auto id : {ImGuiCol_FrameBg, ImGuiCol_PopupBg, ImGuiCol_TitleBg, ImGuiCol_TitleBgActive,
                    ImGuiCol_TitleBgCollapsed, ImGuiCol_MenuBarBg, ImGuiCol_Tab, ImGuiCol_TabDimmed}) set(id,"ui_base");
    set(ImGuiCol_Text,"ui_label"); set(ImGuiCol_Button,"ui_button");
    for (auto id : {ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive, ImGuiCol_Header, ImGuiCol_HeaderHovered, ImGuiCol_HeaderActive,
                    ImGuiCol_SliderGrabActive, ImGuiCol_NavHighlight, ImGuiCol_CheckMark, ImGuiCol_SeparatorActive,
                    ImGuiCol_ResizeGripActive, ImGuiCol_DockingPreview, ImGuiCol_TextSelectedBg}) set(id,"ui_highlight");
    theme().canvas=preferenceColor("graph_color",theme().canvas); theme().tileText=preferenceColor("node_text",theme().tileText);
    theme().text=theme().value=preferenceColor("ui_label",theme().text);
    theme().accent=preferenceColor("ui_highlight",theme().accent);
    theme().accentDim=(theme().accent & 0xffffff) | (70u << 24);
    theme().bg=theme().frame=theme().segment=preferenceColor("ui_base",theme().bg);
    theme().card=preferenceColor("ui_button",theme().card);

}
ImFont* timelineReferenceFont(){
    const auto& p=prefs::runtime();
    return preferenceFont(p.value("ui_font",std::string("Verdana")),(p.value("ui_font_bold",false)?1:0)+(p.value("ui_font_italic",false)?2:0));
}

ImFont* nodeLabelFont(const Node* n) {
    const std::string family=n->ui.value("note_font",prefs::runtime().value("graph_font",std::string("Verdana")));
    const int style = (n->ui.value("note_bold",prefs::runtime().value("graph_bold",false))?1:0)+(n->ui.value("note_italic",prefs::runtime().value("graph_italic",false))?2:0);
    auto it=gLabelFonts.find(family);
    if(it!=gLabelFonts.end() && it->second[style])return it->second[style];
    if (gLabelFaces.count(family) && !gLabelFailed.count({family,style})) gLabelRequested.insert({family,style});
    return n->ui.value("note_bold",false)?theme().medium:theme().regular;
}

const std::vector<std::string>& themeNames() {
    static const std::vector<std::string> n = {"graphite", "forge", "midnight", "neutral"};
    return n;
}

std::string themeLabel(const std::string& name) {
    if (name == "forge") return "Forge (warm, orange)";
    if (name == "graphite") return "Graphite (grey, amber)";
    if (name == "midnight") return "Midnight (blue-black, teal)";
    if (name == "neutral") return "Neutral (mid grey, for grading)";
    return name;
}

namespace {

struct RGB {
    int r, g, b;
};
ImVec4 v4(RGB c, float a = 1.0f) { return ImVec4(c.r / 255.f, c.g / 255.f, c.b / 255.f, a); }
unsigned int u32(RGB c, int a = 255) { return IM_COL32(c.r, c.g, c.b, a); }

struct Palette {
    RGB bg;         // title bars, menu bar, inactive tabs, popups
    RGB panel;      // window background
    RGB card;       // grouped knobs, toolbar segments
    RGB frame;      // input fields
    RGB frameHi;    // hovered / active fields
    RGB button, buttonHi;
    RGB border;
    RGB text, muted, value;
    RGB accent;
    RGB canvas, viewerBg, grid;
    RGB tile, tileText;  // node tile body and its name
    RGB icon;            // toolbar line icons
};

Palette palette(const std::string& name) {
    if (name == "graphite")
        return {{40,40,40},{50,50,50},{56,56,56},{61,61,61},{71,71,71},{65,65,65},{80,80,80},{24,24,24},
                {205,205,205},{145,145,145},{215,215,215},{250,157,25},{50,50,50},{0,0,0},{50,50,50},
                {140,140,140},{0,0,0},{155,155,155}};
    if (name == "midnight")
        return {{17, 22, 32}, {26, 33, 47}, {33, 42, 60}, {15, 19, 28}, {28, 36, 52}, {40, 52, 74}, {54, 70, 98}, {9, 12, 18},
                {208, 220, 238}, {124, 140, 168}, {232, 240, 252}, {61, 219, 217}, {13, 18, 27}, {9, 12, 19}, {30, 38, 54},
                {34, 43, 61}, {226, 234, 246}, {170, 186, 212}};
    if (name == "neutral")
        return {{58, 58, 58}, {72, 72, 72}, {80, 80, 80}, {52, 52, 52}, {60, 60, 60}, {90, 90, 90}, {104, 104, 104}, {44, 44, 44},
                {226, 226, 226}, {160, 160, 160}, {244, 244, 244}, {110, 170, 230}, {56, 56, 56}, {64, 64, 64}, {70, 70, 70},
                {84, 84, 84}, {238, 238, 238}, {200, 200, 200}};
    // forge
    return {{27, 21, 18}, {42, 34, 28}, {52, 42, 35}, {24, 19, 16}, {38, 30, 25}, {66, 50, 38}, {92, 66, 46}, {12, 9, 8},
            {236, 226, 214}, {160, 142, 124}, {250, 242, 232}, {255, 122, 26}, {24, 19, 16}, {16, 12, 10}, {44, 36, 30},
            {50, 40, 33}, {244, 234, 222}, {206, 190, 172}};
}

}  // namespace

void applyTheme(const std::string& requested) {
    std::string name = requested;
    if (const char* pv = std::getenv("STRATA_PREVIEW_THEME"); pv && *pv) name = pv;  // look-development screenshots
    bool known = false;
    for (auto& n : themeNames()) known = known || n == name;
    if (!known) name = "graphite";
    const Palette p = palette(name);
    theme().name = name;

    ImGuiStyle& s = ImGui::GetStyle();
    const float scale = theme().uiScale;
    ImGuiStyle fresh;  // sizes from scratch each time (a theme switch mustn't compound the DPI scale)
    for (int i = 0; i < ImGuiCol_COUNT; ++i) fresh.Colors[i] = s.Colors[i];
    s = fresh;
    s.WindowRounding = 0;
    s.ChildRounding = 0;
    s.FrameRounding = 0;
    s.GrabRounding = 0;
    s.TabRounding = 2;
    s.TabCloseButtonMinWidthUnselected = -1.0f;
    s.PopupRounding = 0;
    s.ScrollbarRounding = 0;
    s.WindowBorderSize = 1;
    s.FrameBorderSize = 1;
    s.WindowPadding = ImVec2(8, 6);
    s.FramePadding = ImVec2(4, 4);   // 14 px type + 8 = 22 px fields, 26 px rows with the spacing
    s.ItemSpacing = ImVec2(4, 2);    // (4 px grid)
    s.ItemInnerSpacing = ImVec2(4, 4);
    s.IndentSpacing = 16;
    s.ScrollbarSize = 10;
    s.GrabMinSize = 10;
    s.DockingSeparatorSize = 2;
    if (scale != 1.0f) s.ScaleAllSizes(scale);  // (below 1 too: the UI scale preference can shrink it)

    ImVec4* c = s.Colors;
    const ImVec4 accent = v4(p.accent);
    c[ImGuiCol_Text] = v4(p.text);
    c[ImGuiCol_TextDisabled] = v4(p.muted);
    c[ImGuiCol_WindowBg] = c[ImGuiCol_ChildBg] = v4(p.panel);
    c[ImGuiCol_PopupBg] = v4(p.bg, 0.98f);
    c[ImGuiCol_Border] = c[ImGuiCol_Separator] = v4(p.border);
    c[ImGuiCol_BorderShadow] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_FrameBg] = v4(p.frame);
    c[ImGuiCol_FrameBgHovered] = v4(p.frameHi);
    c[ImGuiCol_FrameBgActive] = v4(p.frameHi);
    c[ImGuiCol_TitleBg] = c[ImGuiCol_TitleBgCollapsed] = v4(p.bg);
    c[ImGuiCol_TitleBgActive] = v4(p.bg);
    c[ImGuiCol_MenuBarBg] = v4(p.bg);
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = v4(p.button);
    c[ImGuiCol_ScrollbarGrabHovered] = c[ImGuiCol_ScrollbarGrabActive] = v4(p.buttonHi);
    c[ImGuiCol_CheckMark] = accent;
    c[ImGuiCol_SliderGrab] = v4(p.muted);
    c[ImGuiCol_SliderGrabActive] = accent;
    c[ImGuiCol_Button] = v4(p.button);
    c[ImGuiCol_ButtonHovered] = v4(p.buttonHi);
    c[ImGuiCol_ButtonActive] = v4(p.buttonHi);
    c[ImGuiCol_Header] = v4(p.card);
    c[ImGuiCol_HeaderHovered] = v4(p.button);
    c[ImGuiCol_HeaderActive] = v4(p.buttonHi);
    c[ImGuiCol_SeparatorHovered] = c[ImGuiCol_SeparatorActive] = accent;
    c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ResizeGripHovered] = v4(p.buttonHi);
    c[ImGuiCol_ResizeGripActive] = accent;
    c[ImGuiCol_Tab] = c[ImGuiCol_TabDimmed] = v4(p.bg);
    c[ImGuiCol_TabHovered] = v4(p.button);
    c[ImGuiCol_TabSelected] = c[ImGuiCol_TabDimmedSelected] = v4(p.panel);
    c[ImGuiCol_TabSelectedOverline] = ImVec4(0,0,0,0);
    c[ImGuiCol_TabDimmedSelectedOverline] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_DockingPreview] = ImVec4(accent.x, accent.y, accent.z, 0.5f);
    c[ImGuiCol_DockingEmptyBg] = v4(p.bg);
    c[ImGuiCol_TextSelectedBg] = ImVec4(accent.x, accent.y, accent.z, 0.35f);
    c[ImGuiCol_NavHighlight] = accent;
    c[ImGuiCol_PlotHistogram] = accent;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.45f);

    ThemeColors& t = theme();
    t.canvas = u32(p.canvas);
    t.viewerBg = u32(p.viewerBg);
    t.accent = u32(p.accent);
    t.accentDim = u32(p.accent, 70);
    t.card = u32(p.card);
    t.cardBorder = u32(p.border);
    t.frame = u32(p.frame);
    t.grid = u32(p.grid);
    t.tile = u32(p.tile);
    t.tileText = u32(p.tileText);
    t.text = u32(p.text);
    t.muted = u32(p.muted);
    t.value = u32(p.value);
    t.icon = u32(p.icon);
    t.segment = u32(p.frame);
    t.segmentOn = u32(p.button);
    t.bg = u32(p.bg);
}

}  // namespace strata::ui
