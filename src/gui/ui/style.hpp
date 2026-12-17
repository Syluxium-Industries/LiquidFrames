// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "imgui.h"

#include <string>
#include <vector>

namespace liquidframes::ui {

enum class Status { Good, Warn, Bad, Info };

struct Fonts {
    ImFont* regular = nullptr;
    ImFont* bold = nullptr;
    float base = 15.0f;
};

Fonts setup(float scale);
std::string systemFontFile(bool bold);
std::string fontFile(const std::string& family, bool bold);
std::vector<std::string> fontFamilies();
const Fonts& fonts();
float scale();

namespace col {
constexpr ImU32 rgb(unsigned v, unsigned a = 255) {
    return IM_COL32((v >> 16) & 255, (v >> 8) & 255, v & 255, a);
}
inline ImU32 bg = rgb(0x0a1222), header = rgb(0x0d1a33), headerEnd = rgb(0x0a1630), card = rgb(0x111c33),
             tile = rgb(0x0f1b31), listBg = rgb(0x0d1830), border = rgb(0x1d2d4f), raised = rgb(0x182644),
             text = rgb(0xe6f0ff), bodyText = rgb(0xb4c6e4), muted = rgb(0x8ea3c7), textDim = rgb(0x5a6f94),
             faint = rgb(0x5f769e), tabText = rgb(0xa9bbdb), cardTitle = rgb(0x7dd3fc), accent = rgb(0x22d3ee),
             accent2 = rgb(0x34d399), accentHi = rgb(0x67e8f9), accent2Hi = rgb(0x6ee7b7), orbHi = rgb(0xa5f3fc),
             orbLo = rgb(0x10b981), onAccent = rgb(0x04151c), link = rgb(0x22d3ee), input = rgb(0x0b1529),
             inputBorder = rgb(0x22355a), control = rgb(0x2f4a7a), popup = rgb(0x13213d), tableHeader = rgb(0x13213d), frameHover = rgb(0x102040),
             frameActive = rgb(0x12264a), button = rgb(0x172742), buttonHover = rgb(0x1d3156),
             buttonActive = rgb(0x24406e), buttonBorder = rgb(0x263b63), buttonText = rgb(0xdbe8ff),
             buttonOff = rgb(0x121e36), disabledFill = rgb(0x1c2c4a), scrollActive = rgb(0x3a5a90),
             hoverWash = rgb(0xffffff, 13), rowAlt = rgb(0xffffff, 6), knob = rgb(0xe6f0ff), knobHot = rgb(0xffffff), knobRing = rgb(0, 0),
             heroA = rgb(0x10294a), heroB = rgb(0x0b2a35), heroBorder = rgb(0x1f3a5f), statusBg = rgb(0x08101f),
             statusLine = rgb(0x16243f), selection = rgb(0x0e7490, 200), modalDim = rgb(0x050a14, 170),
             notice = rgb(0x0e7490), noticeHover = rgb(0x0891b2), noticeActive = rgb(0x155e75),
             noticeText = rgb(0xe6f0ff), good = rgb(0x6ee7b7), warn = rgb(0xfcd34d), warnStrong = rgb(0xfbbf24),
             bad = rgb(0xfca5a5), info = rgb(0x67e8f9), goodFill = rgb(0x34d399, 38),
             warnFill = rgb(0xfbbf24, 36), badFill = rgb(0xf87171, 38), infoFill = rgb(0x22d3ee, 36);
}

void heading(const char* text);
void cardTitle(const char* text);
void hint(const char* text);
void textBold(const char* text);
void logo(const char* text);

bool pillTab(const char* label, bool selected);
bool checkbox(const char* label, bool* v);
bool radio(const char* label, bool selected);
bool sliderInt(const char* id, int* v, int lo, int hi, const char* format, float width);
bool primaryButton(const char* label, bool enabled = true);
bool button(const char* label, bool enabled = true);
bool bigRoundButton(const char* label, float diameter, bool enabled = true);
void badge(const char* text, Status s);
void engineTag(const char* text);
void stepNumber(int n);

void beginCard(const char* id, const char* title = nullptr, ImU32 fill = col::card, float pad = 20.0f, float width = 0.0f);
void endCard();
void beginHero(const char* id);
void endHero();

void label(const char* text, float width);
void applyColors();

}
