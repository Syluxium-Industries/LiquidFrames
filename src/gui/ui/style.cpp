// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ui/style.hpp"

#include "imgui_internal.h"

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>

namespace liquidframes::ui {

namespace {
Fonts g_fonts;
float g_scale = 1.0f;

ImVec4 v4(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(c); }

std::string systemFont(const char* pattern, std::initializer_list<const char*> fallbacks) {
    std::string cmd = std::string("fc-match -f '%{file}' '") + pattern + "' 2>/dev/null";
    if (FILE* p = popen(cmd.c_str(), "r")) {
        char buf[1024] = {};
        const size_t n = fread(buf, 1, sizeof buf - 1, p);
        pclose(p);
        std::string f(buf, n);
        if (!f.empty() && std::filesystem::exists(f) &&
            (f.ends_with(".ttf") || f.ends_with(".otf") || f.ends_with(".ttc"))) return f;
    }
    for (const char* f : fallbacks)
        if (std::filesystem::exists(f)) return f;
    return {};
}

void gradientFill(ImDrawList* dl, ImVec2 a, ImVec2 b, float rounding, ImU32 c0, ImU32 c1, ImVec2 g0, ImVec2 g1) {
    const int start = dl->VtxBuffer.Size;
    dl->AddRectFilled(a, b, IM_COL32_WHITE, rounding);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, start, dl->VtxBuffer.Size, g0, g1, c0, c1);
}
void gradientCircle(ImDrawList* dl, ImVec2 c, float r, ImU32 c0, ImU32 c1) {
    const int start = dl->VtxBuffer.Size;
    dl->AddCircleFilled(c, r, IM_COL32_WHITE, 96);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, start, dl->VtxBuffer.Size, ImVec2(c.x - r, c.y - r),
                                                  ImVec2(c.x + r, c.y + r), c0, c1);
}
}

std::string fontFile(const std::string& family, bool bold) {
    std::string name;
    for (char c : family)
        if (c != '\'' && c != '\\' && c != ':' && c != '\n') name += c;
    const std::string weight = bold ? ":weight=bold" : ":weight=regular";
    if (!name.empty()) {
        const std::string f = systemFont((name + weight).c_str(), {});
        if (!f.empty()) return f;
    }
    if (bold)
        return systemFont("sans-serif:weight=bold",
            {"/usr/share/fonts/noto/NotoSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf",
             "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/liberation/LiberationSans-Bold.ttf"});
    return systemFont("sans-serif:weight=regular",
        {"/usr/share/fonts/noto/NotoSans-Regular.ttf", "/usr/share/fonts/TTF/DejaVuSans.ttf",
         "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/liberation/LiberationSans-Regular.ttf"});
}

std::string systemFontFile(bool bold) { return fontFile({}, bold); }

std::vector<std::string> fontFamilies() {
    std::vector<std::string> out;
    if (FILE* p = popen("fc-list : family 2>/dev/null", "r")) {
        char line[512];
        while (std::fgets(line, sizeof line, p)) {
            std::string name(line);
            while (!name.empty() && (name.back() == '\n' || name.back() == ' ')) name.pop_back();
            if (const auto comma = name.find(','); comma != std::string::npos) name.erase(comma);
            if (!name.empty()) out.push_back(name);
        }
        pclose(p);
    }
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

const Fonts& fonts() { return g_fonts; }
float scale() { return g_scale; }

Fonts setup(float s) {
    g_scale = s;
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;

    const std::string regular = systemFontFile(false);
    const std::string bold = systemFontFile(true);
    g_fonts.base = std::round(15.0f * s);
    ImFontConfig cfg;
    cfg.OversampleH = 2;
    if (!regular.empty()) g_fonts.regular = io.Fonts->AddFontFromFileTTF(regular.c_str(), g_fonts.base, &cfg);
    if (!g_fonts.regular) g_fonts.regular = io.Fonts->AddFontDefault();
    if (!bold.empty()) g_fonts.bold = io.Fonts->AddFontFromFileTTF(bold.c_str(), g_fonts.base, &cfg);
    if (!g_fonts.bold) g_fonts.bold = g_fonts.regular;
    io.FontDefault = g_fonts.regular;

    ImGuiStyle& st = ImGui::GetStyle();
    st = ImGuiStyle();
    st.WindowPadding = ImVec2(0, 0);
    st.FramePadding = ImVec2(12, 7);
    st.ItemSpacing = ImVec2(10, 10);
    st.ItemInnerSpacing = ImVec2(8, 6);
    st.ScrollbarSize = 10;
    st.GrabMinSize = 18;
    st.WindowRounding = 0;
    st.ChildRounding = 16;
    st.FrameRounding = 12;
    st.PopupRounding = 12;
    st.ScrollbarRounding = 6;
    st.GrabRounding = 9;
    st.TabRounding = 17;
    st.WindowBorderSize = 0;
    st.ChildBorderSize = 1;
    st.FrameBorderSize = 1;
    st.PopupBorderSize = 1;
    st.SelectableTextAlign = ImVec2(0, 0.5f);
    st.ScaleAllSizes(s);
    st.FontSizeBase = g_fonts.base;

    ImVec4* c = st.Colors;
    c[ImGuiCol_Text] = v4(col::text);
    c[ImGuiCol_TextDisabled] = v4(col::rgb(0x5a6f94));
    c[ImGuiCol_WindowBg] = v4(col::bg);
    c[ImGuiCol_ChildBg] = v4(col::card);
    c[ImGuiCol_PopupBg] = v4(col::rgb(0x13213d));
    c[ImGuiCol_Border] = v4(col::border);
    c[ImGuiCol_FrameBg] = v4(col::input);
    c[ImGuiCol_FrameBgHovered] = v4(col::rgb(0x102040));
    c[ImGuiCol_FrameBgActive] = v4(col::rgb(0x12264a));
    c[ImGuiCol_Button] = v4(col::rgb(0x172742));
    c[ImGuiCol_ButtonHovered] = v4(col::rgb(0x1d3156));
    c[ImGuiCol_ButtonActive] = v4(col::rgb(0x24406e));
    c[ImGuiCol_Header] = v4(col::rgb(0x22d3ee, 46));
    c[ImGuiCol_HeaderHovered] = v4(col::rgb(0x22d3ee, 30));
    c[ImGuiCol_HeaderActive] = v4(col::rgb(0x22d3ee, 64));
    c[ImGuiCol_CheckMark] = v4(col::onAccent);
    c[ImGuiCol_SliderGrab] = v4(col::rgb(0xffffff));
    c[ImGuiCol_SliderGrabActive] = v4(col::rgb(0xe6f0ff));
    c[ImGuiCol_ScrollbarBg] = v4(col::rgb(0, 0));
    c[ImGuiCol_ScrollbarGrab] = v4(col::inputBorder);
    c[ImGuiCol_ScrollbarGrabHovered] = v4(col::rgb(0x2f4a7a));
    c[ImGuiCol_ScrollbarGrabActive] = v4(col::rgb(0x3a5a90));
    c[ImGuiCol_Separator] = v4(col::border);
    c[ImGuiCol_TableHeaderBg] = v4(col::rgb(0x13213d));
    c[ImGuiCol_TableBorderLight] = v4(col::border);
    c[ImGuiCol_TableBorderStrong] = v4(col::border);
    c[ImGuiCol_TableRowBg] = v4(col::rgb(0, 0));
    c[ImGuiCol_TableRowBgAlt] = v4(col::rgb(0xffffff, 6));
    c[ImGuiCol_TextSelectedBg] = v4(col::rgb(0x0e7490, 200));
    c[ImGuiCol_NavCursor] = v4(col::cyan);
    c[ImGuiCol_ModalWindowDimBg] = v4(col::rgb(0x050a14, 170));
    return g_fonts;
}

void heading(const char* text) {
    ImGui::PushFont(g_fonts.bold, std::round(26.0f * g_scale));
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

void cardTitle(const char* text) {
    ImGui::PushFont(g_fonts.bold, g_fonts.base);
    ImGui::PushStyleColor(ImGuiCol_Text, col::cardTitle);
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}

void hint(const char* text) {
    ImGui::PushStyleColor(ImGuiCol_Text, col::muted);
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

void textBold(const char* text) {
    ImGui::PushFont(g_fonts.bold, 0.0f);
    ImGui::TextUnformatted(text);
    ImGui::PopFont();
}

void logo(const char* text) {
    ImGui::PushFont(g_fonts.bold, std::round(22.0f * g_scale));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 sz = ImGui::CalcTextSize(text);
    const int start = dl->VtxBuffer.Size;
    ImGui::TextUnformatted(text);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, start, dl->VtxBuffer.Size, p, ImVec2(p.x + sz.x, p.y), col::cyan,
                                                  col::teal);
    ImGui::PopFont();
    ImGui::PushFont(g_fonts.regular, std::round(11.0f * g_scale));
    dl->AddText(ImVec2(p.x + sz.x + 1.0f * g_scale, p.y + 1.0f * g_scale), col::teal, "\u2122");
    ImGui::PopFont();
}

namespace {
bool pill(const char* label, ImVec2& a, ImVec2& b, bool& hovered, bool& held, bool enabled, float padX, float padY) {
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const ImVec2 size(ts.x + padX * 2 * g_scale, ts.y + padY * 2 * g_scale);
    a = ImGui::GetCursorScreenPos();
    b = ImVec2(a.x + size.x, a.y + size.y);
    const ImGuiID id = ImGui::GetID(label);
    ImGui::ItemSize(size);
    if (!ImGui::ItemAdd(ImRect(a, b), id)) return false;
    if (!enabled) {
        hovered = held = false;
        return false;
    }
    const bool pressed = ImGui::ButtonBehavior(ImRect(a, b), id, &hovered, &held);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    return pressed;
}
void centeredText(const char* label, ImVec2 a, ImVec2 b, ImU32 color) {
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const char* end = ImGui::FindRenderedTextEnd(label);
    ImGui::GetWindowDrawList()->AddText(ImVec2(std::floor((a.x + b.x - ts.x) * 0.5f), std::floor((a.y + b.y - ts.y) * 0.5f)),
                                        color, label, end);
}
}

bool pillTab(const char* label, bool selected) {
    ImVec2 a, b;
    bool hovered = false, held = false;
    ImGui::PushFont(g_fonts.bold, 0.0f);
    const bool pressed = pill(label, a, b, hovered, held, true, 18, 7);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = (b.y - a.y) * 0.5f;
    if (selected) gradientFill(dl, a, b, r, col::cyan, col::teal, a, ImVec2(b.x, a.y));
    else if (hovered) dl->AddRectFilled(a, b, col::rgb(0xffffff, 13), r);
    centeredText(label, a, b, selected ? col::onAccent : (hovered ? col::rgb(0xffffff) : col::rgb(0xa9bbdb)));
    ImGui::PopFont();
    return pressed;
}

bool primaryButton(const char* label, bool enabled) {
    ImVec2 a, b;
    bool hovered = false, held = false;
    ImGui::PushFont(g_fonts.bold, 0.0f);
    const bool pressed = pill(label, a, b, hovered, held, enabled, 18, 7);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = (b.y - a.y) * 0.5f;
    if (!enabled) dl->AddRectFilled(a, b, col::rgb(0x1c2c4a), r);
    else if (hovered) gradientFill(dl, a, b, r, col::rgb(0x67e8f9), col::rgb(0x6ee7b7), a, ImVec2(b.x, a.y));
    else gradientFill(dl, a, b, r, col::cyan, col::teal, a, ImVec2(b.x, a.y));
    centeredText(label, a, b, enabled ? col::onAccent : col::rgb(0x5f769e));
    ImGui::PopFont();
    return pressed && enabled;
}

bool button(const char* label, bool enabled) {
    ImVec2 a, b;
    bool hovered = false, held = false;
    const bool pressed = pill(label, a, b, hovered, held, enabled, 16, 7);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float r = (b.y - a.y) * 0.5f;
    dl->AddRectFilled(a, b, !enabled ? col::rgb(0x121e36) : held ? col::rgb(0x24406e) : hovered ? col::rgb(0x1d3156)
                                                                                                 : col::rgb(0x172742), r);
    dl->AddRect(a, b, enabled && hovered ? col::rgb(0x2f4a7a) : col::rgb(0x263b63), r, 1.0f);
    centeredText(label, a, b, enabled ? col::rgb(0xdbe8ff) : col::rgb(0x5a6f94));
    return pressed && enabled;
}

bool bigRoundButton(const char* label, float diameter, bool enabled) {
    const float d = diameter * g_scale;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + d, a.y + d);
    const ImGuiID id = ImGui::GetID(label);
    ImGui::ItemSize(ImVec2(d, d));
    if (!ImGui::ItemAdd(ImRect(a, b), id)) return false;
    bool hovered = false, held = false;
    const bool pressed = enabled && ImGui::ButtonBehavior(ImRect(a, b), id, &hovered, &held);
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(a.x + d * 0.5f, a.y + d * 0.5f);
    const float r = d * 0.5f;
    if (!enabled) {
        dl->AddCircleFilled(c, r, col::rgb(0x1c2c4a), 96);
    } else {
        for (int i = 4; i > 0; --i) dl->AddCircleFilled(c, r + float(i) * 3.0f * g_scale, col::rgb(0x22d3ee, unsigned(6 * (5 - i))), 96);
        gradientCircle(dl, c, r, hovered ? col::rgb(0xa5f3fc) : col::rgb(0x67e8f9), hovered ? col::rgb(0x34d399) : col::rgb(0x10b981));
        dl->AddCircleFilled(ImVec2(c.x - r * 0.28f, c.y - r * 0.32f), r * 0.42f, col::rgb(0xffffff, hovered ? 40 : 28), 64);
    }
    ImGui::PushFont(g_fonts.bold, std::round(24.0f * g_scale));
    centeredText(label, a, b, enabled ? col::onAccent : col::rgb(0x5f769e));
    ImGui::PopFont();
    return pressed;
}

void badge(const char* text, Status s) {
    static const ImU32 fill[] = {col::rgb(0x34d399, 38), col::rgb(0xfbbf24, 36), col::rgb(0xf87171, 38), col::rgb(0x22d3ee, 36)};
    static const ImU32 ink[] = {col::rgb(0x6ee7b7), col::rgb(0xfcd34d), col::rgb(0xfca5a5), col::rgb(0x67e8f9)};
    ImGui::PushFont(g_fonts.bold, 0.0f);
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + ts.x + 24 * g_scale, a.y + ts.y + 6 * g_scale);
    ImGui::Dummy(ImVec2(b.x - a.x, b.y - a.y));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, fill[int(s)], (b.y - a.y) * 0.5f);
    centeredText(text, a, b, ink[int(s)]);
    ImGui::PopFont();
}

void engineTag(const char* text) {
    ImGui::PushFont(g_fonts.bold, std::round(12.5f * g_scale));
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + ts.x + 22 * g_scale, a.y + ts.y + 8 * g_scale);
    ImGui::Dummy(ImVec2(b.x - a.x, b.y - a.y));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, col::rgb(0x22d3ee, 26), 10 * g_scale);
    dl->AddRect(a, b, col::rgb(0x22d3ee, 90), 10 * g_scale, 1.0f);
    centeredText(text, a, b, col::cardTitle);
    ImGui::PopFont();
}

void stepNumber(int n) {
    const float d = 26 * g_scale;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(d, d));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    gradientCircle(dl, ImVec2(a.x + d * 0.5f, a.y + d * 0.5f), d * 0.5f, col::cyan, col::teal);
    char buf[8];
    std::snprintf(buf, sizeof buf, "%d", n);
    ImGui::PushFont(g_fonts.bold, 0.0f);
    centeredText(buf, a, ImVec2(a.x + d, a.y + d), col::onAccent);
    ImGui::PopFont();
}

void beginCard(const char* id, const char* title, ImU32 fill, float pad, float width) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, fill);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(pad * g_scale, (pad - 2) * g_scale));
    ImGui::BeginChild(id, ImVec2(width * g_scale, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY |
                                                           ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10 * g_scale, 9 * g_scale));
    if (title) cardTitle(title);
}

void endCard() {
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
}

bool sliderInt(const char* id, int* v, int lo, int hi, const char* format, float width) {
    const float valueW = 74 * g_scale;
    const float h = ImGui::GetFrameHeight();
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const ImVec2 b(a.x + width, a.y + h);
    const ImGuiID gid = ImGui::GetID(id);
    ImGui::ItemSize(ImVec2(width, h));
    if (!ImGui::ItemAdd(ImRect(a, b), gid)) return false;
    const bool disabled = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    const float knob = 9 * g_scale;
    const float x0 = a.x + knob, x1 = b.x - valueW - knob;
    const ImRect valueRect(ImVec2(b.x - valueW + 6 * g_scale, a.y), b);
    const ImGuiID vid = gid + 1;
    ImGuiStorage* store = ImGui::GetStateStorage();
    const bool editing = !disabled && store->GetBool(vid, false);
    bool hovered = false, held = false;
    const bool trackPressed = ImGui::ButtonBehavior(ImRect(ImVec2(a.x, a.y), ImVec2(b.x - valueW, b.y)), gid, &hovered, &held,
                                                    ImGuiButtonFlags_PressedOnClick);
    bool valueHovered = false, valueHeld = false;
    const bool valuePressed = !editing && ImGui::ButtonBehavior(valueRect, vid, &valueHovered, &valueHeld, ImGuiButtonFlags_PressedOnClick);
    if (!disabled && !editing && (valuePressed || (trackPressed && ImGui::GetIO().KeyCtrl))) {
        store->SetBool(vid, true);
        store->SetBool(vid + 2, false);
        held = false;
    }
    bool typedChange = false;
    if (!disabled && store->GetBool(vid, false)) {
        static char text[16];
        const ImVec2 resume = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(valueRect.Min.x, a.y));
        ImGui::SetNextItemWidth(valueRect.GetWidth());
        if (!store->GetBool(vid + 2, false)) {
            std::snprintf(text, sizeof text, "%d", *v);
            ImGui::SetKeyboardFocusHere();
            store->SetBool(vid + 2, true);
        }
        ImGui::PushID(int(vid));
        const bool enter = ImGui::InputText("##type", text, sizeof text,
                                            ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
        const bool cancel = ImGui::IsItemActive() && ImGui::IsKeyPressed(ImGuiKey_Escape);
        const bool done = enter || ImGui::IsItemDeactivated();
        ImGui::PopID();
        ImGui::SetCursorScreenPos(resume);
        if (cancel || done) {
            store->SetBool(vid, false);
            if (!cancel && text[0]) {
                const int typed = std::clamp(std::atoi(text), lo, hi);
                if (typed != *v) {
                    *v = typed;
                    typedChange = true;
                }
            }
        }
        held = false;
    }
    if (valueHovered && !disabled) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
        ImGui::SetTooltip("Click to type a value");
    }
    bool changed = typedChange;
    if (held && !disabled) {
        const float t = std::clamp((ImGui::GetIO().MousePos.x - x0) / std::max(1.0f, x1 - x0), 0.0f, 1.0f);
        const int nv = lo + int(std::lround(t * float(hi - lo)));
        if (nv != *v) { *v = nv; changed = true; }
    }
    if ((hovered || held) && !disabled) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const float alpha = disabled ? 0.45f : 1.0f;
    auto fade = [&](ImU32 c) { return (c & 0x00ffffffu) | (ImU32(float(c >> 24) * alpha) << 24); };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cy = a.y + h * 0.5f, th = 3 * g_scale;
    const float t = hi > lo ? float(std::clamp(*v, lo, hi) - lo) / float(hi - lo) : 0.0f;
    const float kx = x0 + t * (x1 - x0);
    dl->AddRectFilled(ImVec2(x0, cy - th), ImVec2(x1, cy + th), fade(col::border), th);
    if (kx > x0 + 1) {
        const int start = dl->VtxBuffer.Size;
        dl->AddRectFilled(ImVec2(x0, cy - th), ImVec2(kx, cy + th), IM_COL32_WHITE, th);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, start, dl->VtxBuffer.Size, ImVec2(x0, cy), ImVec2(x1, cy),
                                                      fade(col::cyan), fade(col::teal));
    }
    dl->AddCircleFilled(ImVec2(kx, cy), knob, fade(held || hovered ? col::rgb(0xffffff) : col::rgb(0xe6f0ff)), 32);
    char buf[64];
    std::snprintf(buf, sizeof buf, format, *v);
    const ImVec2 ts = ImGui::CalcTextSize(buf);
    if (!(!disabled && store->GetBool(vid, false)))
        dl->AddText(ImVec2(b.x - ts.x, cy - ts.y * 0.5f), fade(valueHovered && !disabled ? col::cyan : col::text), buf);
    if (valueHovered && !disabled)
        dl->AddLine(ImVec2(b.x - ts.x, cy + ts.y * 0.5f), ImVec2(b.x, cy + ts.y * 0.5f), fade(col::cyan), 1.0f);
    return changed;
}

bool checkbox(const char* label, bool* v) {
    const float box = ImGui::GetFrameHeight() * 0.72f;
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float h = std::max(box, ts.y) + 4 * g_scale;
    const ImVec2 b(a.x + box + 10 * g_scale + ts.x, a.y + h);
    const ImGuiID id = ImGui::GetID(label);
    ImGui::ItemSize(ImVec2(b.x - a.x, h));
    if (!ImGui::ItemAdd(ImRect(a, b), id)) return false;
    bool hovered = false, held = false;
    const bool disabled = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    const bool pressed = ImGui::ButtonBehavior(ImRect(a, b), id, &hovered, &held);
    if (pressed) *v = !*v;
    if (hovered && !disabled) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 ba(a.x, a.y + (h - box) * 0.5f), bb(ba.x + box, ba.y + box);
    const float r = 6 * g_scale;
    const float alpha = disabled ? 0.45f : 1.0f;
    auto fade = [&](ImU32 c) { return (c & 0x00ffffffu) | (ImU32(float(c >> 24) * alpha) << 24); };
    if (*v) {
        const int start = dl->VtxBuffer.Size;
        dl->AddRectFilled(ba, bb, IM_COL32_WHITE, r);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, start, dl->VtxBuffer.Size, ba, bb, fade(col::cyan), fade(col::teal));
        const float t = box;
        dl->AddPolyline(std::array<ImVec2, 3>{ImVec2(ba.x + t * 0.24f, ba.y + t * 0.52f), ImVec2(ba.x + t * 0.43f, ba.y + t * 0.70f),
                                              ImVec2(ba.x + t * 0.77f, ba.y + t * 0.32f)}.data(),
                        3, fade(col::onAccent), 2.2f * g_scale);
    } else {
        dl->AddRectFilled(ba, bb, fade(col::input), r);
        dl->AddRect(ba, bb, fade(hovered ? col::cyan : col::rgb(0x2f4a7a)), r, 1.0f);
    }
    dl->AddText(ImVec2(bb.x + 10 * g_scale, a.y + (h - ts.y) * 0.5f), fade(col::text), label, ImGui::FindRenderedTextEnd(label));
    return pressed;
}

bool radio(const char* label, bool selected) {
    const float box = ImGui::GetFrameHeight() * 0.72f;
    const ImVec2 ts = ImGui::CalcTextSize(label, nullptr, true);
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const float h = std::max(box, ts.y) + 4 * g_scale;
    const ImVec2 b(a.x + box + 10 * g_scale + ts.x, a.y + h);
    const ImGuiID id = ImGui::GetID(label);
    ImGui::ItemSize(ImVec2(b.x - a.x, h));
    if (!ImGui::ItemAdd(ImRect(a, b), id)) return false;
    bool hovered = false, held = false;
    const bool disabled = (ImGui::GetItemFlags() & ImGuiItemFlags_Disabled) != 0;
    const bool pressed = ImGui::ButtonBehavior(ImRect(a, b), id, &hovered, &held);
    if (hovered && !disabled) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 c(a.x + box * 0.5f, a.y + h * 0.5f);
    const float r = box * 0.5f;
    const float alpha = disabled ? 0.45f : 1.0f;
    auto fade = [&](ImU32 col) { return (col & 0x00ffffffu) | (ImU32(float(col >> 24) * alpha) << 24); };
    if (selected) {
        const int start = dl->VtxBuffer.Size;
        dl->AddCircleFilled(c, r, IM_COL32_WHITE, 32);
        ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, start, dl->VtxBuffer.Size, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r),
                                                      fade(col::cyan), fade(col::teal));
        dl->AddCircleFilled(c, r * 0.38f, fade(col::onAccent), 24);
    } else {
        dl->AddCircleFilled(c, r, fade(col::input), 32);
        dl->AddCircle(c, r, fade(hovered ? col::cyan : col::rgb(0x2f4a7a)), 32, 1.0f);
    }
    dl->AddText(ImVec2(a.x + box + 10 * g_scale, a.y + (h - ts.y) * 0.5f), fade(col::text), label, ImGui::FindRenderedTextEnd(label));
    return pressed;
}

void beginHero(const char* id) {
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col::rgb(0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, col::rgb(0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(34 * g_scale, 30 * g_scale));
    ImGui::BeginChild(id, ImVec2(0, 0), ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding |
                                              ImGuiChildFlags_Borders);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetWindowPos();
    const ImVec2 b(a.x + ImGui::GetWindowWidth(), a.y + ImGui::GetWindowHeight());
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(0);
    gradientFill(dl, a, b, 22 * g_scale, col::rgb(0x10294a), col::rgb(0x0b2a35), a, b);
    dl->AddRect(a, b, col::rgb(0x1f3a5f), 22 * g_scale, 1.0f);
    dl->ChannelsSetCurrent(1);
}

void endHero() {
    ImGui::GetWindowDrawList()->ChannelsMerge();
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor(2);
}

void label(const char* text, float width) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(text);
    ImGui::SameLine(width * g_scale);
}

}
