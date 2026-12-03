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
inline constexpr ImU32 bg = rgb(0x0a1222), header = rgb(0x0d1a33), card = rgb(0x111c33), tile = rgb(0x0f1b31),
                       border = rgb(0x1d2d4f), raised = rgb(0x182644), text = rgb(0xe6f0ff), muted = rgb(0x8ea3c7),
                       cardTitle = rgb(0x7dd3fc), cyan = rgb(0x22d3ee), teal = rgb(0x34d399), onAccent = rgb(0x04151c),
                       input = rgb(0x0b1529), inputBorder = rgb(0x22355a);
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

}
