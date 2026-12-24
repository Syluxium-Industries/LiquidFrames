// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#include "ui/app.hpp"
#include "ui/theme.hpp"
#include "imgui_internal.h"

#include "gpu/pci.hpp"

#include "common/paths.hpp"
#include "common/processes.hpp"
#include "gpu/report.hpp"
#include "common/reported_gpu.hpp"
#include "platform/window.hpp"
#include "ui/style.hpp"

#include "imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace liquidframes::ui {

namespace {
void openExternal(const std::string& target) {
    char* argv[] = {const_cast<char*>("xdg-open"), const_cast<char*>(target.c_str()), nullptr};
    pid_t pid = 0;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    if (posix_spawnp(&pid, "xdg-open", &fa, nullptr, argv, environ) == 0) {
        std::thread([pid] { int st; waitpid(pid, &st, 0); }).detach();
    }
    posix_spawn_file_actions_destroy(&fa);
}
}


namespace {

constexpr const char* kService = "io.github.liquidframes";
constexpr const char* kProbePlugin = "liquidframes-probe";
constexpr const char* kFullscreenPlugin = "liquidframes-fullscreen";

std::string prettyPath(const std::string& p) {
    const std::string home = homeDir().string();
    if (!home.empty() && home != "/" && (p == home || p.rfind(home + "/", 0) == 0)) return "~" + p.substr(home.size());
    return p;
}

std::string runtimeFile(const char* name) {
    const char* rt = std::getenv("XDG_RUNTIME_DIR");
    return std::string(rt && *rt ? rt : "/tmp") + "/" + name;
}

std::string fmt(const char* f, auto... a) {
    char buf[512];
    std::snprintf(buf, sizeof buf, f, a...);
    return buf;
}

std::string shortGpuName(const std::string& n) {
    const size_t p = n.rfind(" (");
    return p != std::string::npos && n.back() == ')' ? n.substr(0, p) : n;
}

void tooltip(const char* text) {
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort)) ImGui::SetTooltip("%s", text);
}

constexpr PresentMode kPresentModes[] = {PresentMode::Fifo, PresentMode::FifoRelaxed, PresentMode::Mailbox,
                                         PresentMode::Immediate};
constexpr ScalingMode kScalingModes[] = {ScalingMode::Off,     ScalingMode::FSR1,     ScalingMode::Integer,
                                         ScalingMode::NearestNeighbor, ScalingMode::Bilinear, ScalingMode::Fsr31Xess};

}

WindowProbe::~WindowProbe() {
    stopKWin();
    if (!fullscreenPath_.empty()) {
        if (bus_->isOpen()) bus_->call("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "unloadScript",
                                       {dbus::Value::s(kFullscreenPlugin)});
        unlink(fullscreenPath_.c_str());
    }
}

bool WindowProbe::startKWin() {
    if (!bus_->isOpen() || !bus_->nameHasOwner("org.kde.KWin")) return false;
    scriptPath_ = runtimeFile("liquidframes-probe.js");
    std::ofstream f(scriptPath_, std::ios::trunc);
    if (!f) return false;
    f << "const w = workspace.activeWindow;\n"
         "callDBus(\"" << kService << "\", \"/Probe\", \"io.github.liquidframes.Probe\", \"report\",\n"
         "         w ? w.pid : 0, w ? String(w.resourceClass) : \"\", w ? String(w.caption) : \"\");\n";
    f.close();
    bus_->call("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "unloadScript", {dbus::Value::s(kProbePlugin)});
    auto id = bus_->call("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "loadScript",
                         {dbus::Value::s(scriptPath_), dbus::Value::s(kProbePlugin)});
    if (!id || id->body.empty() || id->body[0].num < 0) return false;
    if (!bus_->call("org.kde.KWin", "/Scripting/Script" + std::to_string(id->body[0].num), "org.kde.kwin.Script", "run", {})) {
        stopKWin();
        return false;
    }
    return true;
}

void WindowProbe::stopKWin() {
    if (scriptPath_.empty()) return;
    if (bus_->isOpen()) bus_->call("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "unloadScript",
                                   {dbus::Value::s(kProbePlugin)});
    unlink(scriptPath_.c_str());
    scriptPath_.clear();
}

void WindowProbe::start() {
    if (busy_) return;
    busy_ = true;
    kwin_ = startKWin();
    deadline_ = Clock::now() + std::chrono::milliseconds(1500);
}

bool WindowProbe::poll(std::optional<WindowInfo>& found, std::string& error) {
    if (!busy_) return false;
    auto fallback = [&](const std::string& why) {
        stopKWin();
        busy_ = false;
        std::string err;
        found = activeWindowX11(&err);
        if (!found) error = why.empty() ? err : why + "; " + err;
        return true;
    };
    if (!kwin_) return fallback({});
    for (const auto& m : bus_->pending()) {
        if (m.member != "report" || m.path != "/Probe") continue;
        bus_->reply(m);
        if (m.body.size() >= 3 && m.body[0].num > 0) {
            stopKWin();
            busy_ = false;
            found = WindowInfo{int(m.body[0].num), m.body[2].str, m.body[1].str, "kwin"};
            return true;
        }
        return fallback("KWin reported no active window");
    }
    if (Clock::now() > deadline_) return fallback("KWin did not answer");
    return false;
}

void WindowProbe::setFullscreen(int pid, bool on) {
    if (bus_->isOpen() && bus_->nameHasOwner("org.kde.KWin")) {
        fullscreenPath_ = runtimeFile("liquidframes-fullscreen.js");
        std::ofstream f(fullscreenPath_, std::ios::trunc);
        f << "for (const w of workspace.windowList()) {\n"
             "    if (w.pid === " << pid << " && w.normalWindow) w.fullScreen = " << (on ? "true" : "false") << ";\n}\n";
        f.close();
        bus_->call("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "unloadScript", {dbus::Value::s(kFullscreenPlugin)});
        auto id = bus_->call("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "loadScript",
                             {dbus::Value::s(fullscreenPath_), dbus::Value::s(kFullscreenPlugin)});
        if (id && !id->body.empty() && id->body[0].num >= 0) {
            bus_->call("org.kde.KWin", "/Scripting/Script" + std::to_string(id->body[0].num), "org.kde.kwin.Script", "run", {});
            unloadFullscreenAt_ = Clock::now() + std::chrono::seconds(1);
            return;
        }
    }
    setFullscreenX11(pid, on);
}

void WindowProbe::tick() {
    if (!fullscreenPath_.empty() && Clock::now() > unloadFullscreenAt_) {
        bus_->call("org.kde.KWin", "/Scripting", "org.kde.kwin.Scripting", "unloadScript", {dbus::Value::s(kFullscreenPlugin)});
        unlink(fullscreenPath_.c_str());
        fullscreenPath_.clear();
    }
}

App::App(gui::Window* window) : window_(window) {
    std::string err;
    config_ = loadConfig(defaultConfigPath(), &err);
    if (!err.empty()) saveError_ = "Could not read the config file, defaults are shown: " + err;
    if (bus_.open()) bus_.requestName(kService);
    probe_ = std::make_unique<WindowProbe>(&bus_);
    refreshGpus();
    refreshLayer();
    refreshRunning();
    loadEditor();
    std::snprintf(overlayText_, sizeof overlayText_, "%s", config_.overlay.customText.c_str());
    overlayPickCards_ = !config_.overlay.cards.empty();
    overlay_.configure(config_.overlay, gpus_);
#if defined(__aarch64__)
    constexpr bool arm = true;
#else
    constexpr bool arm = false;
#endif
    installer_ = std::make_unique<update::Installer>();
    if (update::detectInstallation().kind == update::InstallKind::SystemPackage) return;
    updates_ = std::make_unique<update::Checker>(LIQUIDFRAMES_VERSION, LIQUIDFRAMES_REV, arm);
    if (config_.updateCheck) updates_->start(false);
}

App::~App() { saveNow(); }

void App::autoUpdate() {
    if (!config_.updateAuto || autoStarted_ || !updates_ || updates_->state() != update::State::Available) return;
    const update::Latest l = updates_->latest();
    if (!installer_->canInstall(l)) return;
    autoStarted_ = true;
    installer_->start(l);
}

void App::updateNotice() {
    if (!updates_) return;
    const bool done = installer_->state() == update::InstallState::Done;
    if (!done && (updateHidden_ || updates_->state() != update::State::Available)) return;
    const char* text = done ? "Update installed. Click to restart LiquidFrames"
                            : "An update is available. Click to see the changes and install";
    const float s = scale();
    const ImVec2 pad(14 * s, 7 * s);
    const ImVec2 size(ImGui::CalcTextSize(text).x + pad.x * 2, ImGui::GetFontSize() + pad.y * 2);
    const ImVec2 keep = ImGui::GetCursorPos();
    ImGui::SetCursorPos(ImVec2(keep.x + ImGui::GetContentRegionAvail().x - size.x, keep.y));
    ImGui::PushStyleColor(ImGuiCol_Button, col::notice);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, col::noticeHover);
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, col::noticeActive);
    ImGui::PushStyleColor(ImGuiCol_Text, col::noticeText);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, size.y * 0.5f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, pad);
    if (ImGui::Button(text, size)) updateOpen_ = true;
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(4);
    ImGui::SetCursorPos(ImVec2(keep.x, keep.y + size.y + 8 * s));
}

void App::updateDialog() {
    if (updateOpen_) {
        ImGui::OpenPopup("LiquidFrames update");
        updateOpen_ = false;
    }
    const float s = scale();
    ImGui::SetNextWindowSize(ImVec2(620 * s, 520 * s), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("LiquidFrames update", nullptr, ImGuiWindowFlags_NoSavedSettings)) return;
    const update::Latest l = updates_->latest();
    const update::InstallState st = installer_->state();
    textBold(("LiquidFrames " + l.version + (l.title.empty() ? "" : ": " + l.title)).c_str());
    hint(("You have LiquidFrames " LIQUIDFRAMES_VERSION ". " + l.summary).c_str());
    const float footer = ImGui::GetFrameHeightWithSpacing() * 2 + 24 * s;
    ImGui::BeginChild("##changes", ImVec2(0, -footer), ImGuiChildFlags_Borders);
    if (l.newer.empty()) hint("The files of this version were re-issued with fixes.");
    for (const auto& r : l.newer) {
        textBold(("LiquidFrames " + r.version + (r.date.empty() ? "" : "  (" + r.date + ")")).c_str());
        if (!r.title.empty()) hint(r.title.c_str());
        auto list = [](const char* name, const std::vector<std::string>& items) {
            if (items.empty()) return;
            ImGui::TextUnformatted(name);
            for (const auto& i : items) {
                ImGui::Bullet();
                ImGui::TextWrapped("%s", i.c_str());
            }
        };
        list("New", r.added);
        list("Improved", r.improved);
        list("Fixed", r.fixed);
        list("Notes", r.notes);
        ImGui::Dummy(ImVec2(0, 6 * s));
    }
    ImGui::EndChild();
    std::string why;
    const bool can = installer_->canInstall(l, &why);
    switch (st) {
        case update::InstallState::Downloading:
            ImGui::ProgressBar(float(installer_->progress()), ImVec2(-1, 0), "Downloading");
            break;
        case update::InstallState::Verifying: ImGui::ProgressBar(1.0f, ImVec2(-1, 0), "Checking the signature"); break;
        case update::InstallState::Installing: ImGui::ProgressBar(1.0f, ImVec2(-1, 0), "Installing"); break;
        case update::InstallState::Done:
            hint(("LiquidFrames " + installer_->installedVersion() + " is installed. Your settings are kept.").c_str());
            if (primaryButton("Restart now")) {
                if (installer_->relaunch()) quit_ = true;
            }
            ImGui::SameLine();
            if (button("Later")) ImGui::CloseCurrentPopup();
            break;
        default:
            if (st == update::InstallState::Failed) hint(("The update did not install: " + installer_->error() + ".").c_str());
            else if (!can) hint(("In-app install is not possible here: " + why + ".").c_str());
            else hint(("Installs the " + std::string(update::detectInstallation().describe()) + " version in place; your settings are kept.").c_str());
            if (can && primaryButton(st == update::InstallState::Failed ? "Try again" : "Install")) installer_->start(l);
            if (can) ImGui::SameLine();
            if (button("Download page")) openExternal(l.download);
            ImGui::SameLine();
            if (button("Not now")) {
                updateHidden_ = true;
                ImGui::CloseCurrentPopup();
            }
            break;
    }
    ImGui::EndPopup();
}

void App::refreshGpus() {
    gpuError_.clear();
    gpus_ = enumerateGpus(&gpuError_);
    std::vector<GpuIdentity> present;
    for (const auto& g : gpus_) present.push_back({g.uuidString(), g.vendorId, g.deviceId, g.name});
    bool changed = false;
    auto fix = [&](Profile& p) {
        if (p.frameGenGpu.empty()) return;
        const std::string now = resolveGpu(p.frameGenGpu, p.frameGenGpuModel, present);
        if (now != p.frameGenGpu) { p.frameGenGpu = now; changed = true; }
        for (const auto& g : present)
            if (g.uuid == p.frameGenGpu && p.frameGenGpuModel != gpuModel(g)) { p.frameGenGpuModel = gpuModel(g); changed = true; }
    };
    fix(config_.defaults);
    for (auto& g : config_.games) fix(g);
    if (changed) edited();
}

bool App::tickOverlay() {
    if (!overlay_.tick()) return false;
    config_.overlay = overlay_.config();
    edited();
    return true;
}

void App::edited() {
    overlay_.configure(config_.overlay, gpus_);
    savePending_ = true;
    saveAt_ = Clock::now() + std::chrono::milliseconds(400);
}

void App::saveNow() {
    if (!savePending_) return;
    savePending_ = false;
    std::string err;
    saveError_ = saveConfig(config_, defaultConfigPath(), &err) ? std::string() : err;
    savedOnce_ = saveError_.empty();
}

int App::idleRedrawMs() const {
    if (countdown_ > 0 || probing_ || savePending_) return 100;
    if (installer_) {
        const auto st = installer_->state();
        if (st == update::InstallState::Downloading || st == update::InstallState::Verifying ||
            st == update::InstallState::Installing)
            return 100;
    }
    return page_ == 0 ? 1000 : 2000;
}

void App::refreshRunning() {
    running_ = ipc::listLayers();
    std::sort(running_.begin(), running_.end(), [](const auto& a, const auto& b) {
        if (a.active != b.active) return a.active;
        return a.process < b.process;
    });
    runningAt_ = Clock::now();
    syncGameFiles();
}

void App::syncGameFiles(bool now) {
    if (!now && Clock::now() - gameFilesAt_ < std::chrono::seconds(10)) return;
    gameFilesAt_ = Clock::now();
    if (!bundleRead_) {
        bundle_ = gamefiles::bundle();
        bundleRead_ = true;
    }
    bool learned = false;
    for (const auto& l : running_) {
        if (l.gameExe.empty() && l.xessFile.empty()) continue;
        for (auto& g : config_.games) {
            if (g.scaling != ScalingMode::Fsr31Xess || !g.matches(l.process)) continue;
            if (!g.gameFolder.empty() && l.xessFile.empty()) continue;
            const std::string key = std::to_string(l.pid) + "|" + l.xessFile;
            if (!folderSearched_.insert(key).second) continue;
            const std::string folder = gamefiles::findXessFolder(l.gameExe, l.xessFile).string();
            if (!folder.empty() && folder != g.gameFolder) {
                if (!g.gameFolder.empty()) {
                    std::string ignored;
                    gamefiles::remove(g.gameFolder, bundle_, &ignored);
                }
                g.gameFolder = folder;
                learned = true;
            }
        }
    }
    for (auto& g : config_.games) {
        auto& [message, problem] = gameFiles_[g.name];
        message.clear();
        problem = false;
        const bool want = g.scaling == ScalingMode::Fsr31Xess;
        if (g.gameFolder.empty()) {
            if (want) message = "Start the game once: LiquidFrames then finds its folder and puts the files there.";
            continue;
        }
        const auto st = gamefiles::state(g.gameFolder, bundle_);
        std::string err;
        if (want) {
            if (!bundle_.ok()) {
                message = "This copy of LiquidFrames has no FSR 3.1 files.";
                problem = true;
            } else if (st == gamefiles::State::NoXess) {
                message = "No libxess.dll found in " + prettyPath(g.gameFolder) +
                          ". This option works in games that offer XeSS.";
                problem = true;
            } else if (st != gamefiles::State::Installed && !gamefiles::install(g.gameFolder, bundle_, &err)) {
                message = "Could not install: " + err;
                problem = true;
            } else {
                message = "Installed in " + prettyPath(g.gameFolder) +
                          ". Choose XeSS in the game's graphics settings; restart the game if it was running.";
            }
        } else if ((st == gamefiles::State::Installed || st == gamefiles::State::Outdated) &&
                   !gamefiles::remove(g.gameFolder, bundle_, &err)) {
            message = "Could not restore the game's files: " + err;
            problem = true;
        }
    }
    if (learned) edited();
}

void App::fsrWarningPopup() {
    const float s = scale();
    if (openFsrWarning_) {
        ImGui::OpenPopup("Anti-cheat warning");
        openFsrWarning_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(560 * s, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22 * s, 20 * s));
    if (ImGui::BeginPopupModal("Anti-cheat warning", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
        cardTitle("Anti-cheat warning");
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + 516 * s);
        ImGui::TextWrapped("This option changes files in the game's folder. Games with anti-cheat may see changed "
                           "files as cheating and kick or ban you. Don't use it in online games with anti-cheat.");
        ImGui::PopTextWrapPos();
        ImGui::Dummy(ImVec2(0, 6 * s));
        if (primaryButton("Use it")) {
            if (pendingFsr_ > 0 && pendingFsr_ <= int(config_.games.size())) {
                config_.games[size_t(pendingFsr_ - 1)].scaling = ScalingMode::Fsr31Xess;
                edited();
                syncGameFiles(true);
            }
            pendingFsr_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (button("Cancel")) {
            pendingFsr_ = -1;
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

Profile* App::current() {
    if (selected_ <= 0 || selected_ > int(config_.games.size())) return &config_.defaults;
    return &config_.games[size_t(selected_ - 1)];
}

void App::loadEditor() {
    const Profile* p = current();
    std::snprintf(nameBuf_, sizeof nameBuf_, "%s", p->name.c_str());
    std::string m;
    for (const auto& e : p->match) m += (m.empty() ? "" : ", ") + e;
    std::snprintf(matchBuf_, sizeof matchBuf_, "%s", m.c_str());
}

void App::storeIdentity() {
    Profile* p = current();
    if (p == &config_.defaults) return;
    std::string name = nameBuf_;
    while (!name.empty() && name.back() == ' ') name.pop_back();
    if (!name.empty() && name != p->name && name != "Default" && !config_.findGame(name)) p->name = name;
    p->match.clear();
    std::string s = matchBuf_;
    for (size_t start = 0; start <= s.size();) {
        size_t end = s.find(',', start);
        if (end == std::string::npos) end = s.size();
        std::string part = s.substr(start, end - start);
        part.erase(0, part.find_first_not_of(' '));
        while (!part.empty() && part.back() == ' ') part.pop_back();
        if (!part.empty()) p->match.push_back(part);
        start = end + 1;
    }
    edited();
}

void App::setStatus(std::string text, bool error) {
    status_ = std::move(text);
    statusError_ = error;
}

void App::startHook() {
    countdown_ = std::max(1, config_.hookDelaySeconds);
    nextTick_ = Clock::now() + std::chrono::seconds(1);
    setStatus(fmt("Click your game window now. Hooking the focused window in %d s...", countdown_), false);
}

void App::finishHook(const WindowInfo& w) {
    const std::string title = w.title.empty() ? w.windowClass : w.title;
    if ((window_ && window_->focused()) || w.pid == int(getpid())) {
        setStatus("LiquidFrames itself had focus: click the game window during the countdown.", true);
        return;
    }
    auto target = ipc::findHookable(w.pid);
    if (!target) {
        std::string proc;
        if (std::ifstream f("/proc/" + std::to_string(w.pid) + "/comm"); f) std::getline(f, proc);
        static const char* desktop[] = {"plasmashell", "kwin_wayland", "kwin_x11", "gnome-shell", "xfce4-panel",
                                        "xfdesktop", "Xwayland", "cinnamon", "mutter", "budgie-panel", "lxqt-panel",
                                        "waybar", "nautilus", "dolphin", "nemo", "thunar"};
        bool isDesktop = title.empty() && proc.empty();
        for (const char* d : desktop) isDesktop = isDesktop || proc == d;
        if (isDesktop) {
            setStatus("The desktop or a panel had focus when the countdown ended, not a game. Press Start again and "
                      "click inside the game's window until the countdown ends. Already hooked games stay hooked.",
                      true);
            return;
        }
        const std::string name = !title.empty() ? title : proc;
        setStatus(fmt("\"%s\" (%s, PID %d) can't be hooked: LiquidFrames hasn't loaded into it. Start the game "
                      "after setting up click to hook (games already running then need a restart). Only Vulkan games "
                      "(including DXVK and VKD3D-Proton) work. Already hooked games stay hooked.",
                      name.c_str(), proc.empty() ? "unknown program" : proc.c_str(), w.pid), true);
        return;
    }
    ipc::Command c;
    c.active = true;
    c.profile = hookProfile_;
    if (!ipc::sendCommand(target->pid, c)) {
        setStatus("Could not send the hook command.", true);
        return;
    }
    applyFullscreen(w.pid, target->process, true);
    setStatus(fmt("Hooked \"%s\" (%s, PID %d) with profile %s.", title.c_str(), target->process.c_str(), target->pid,
                  hookProfile_ == "auto" ? "Auto" : hookProfile_.c_str()), false);
    runningAt_ = Clock::now() - std::chrono::milliseconds(600);
}

void App::hook(int pid, bool on) {
    ipc::Command c;
    c.active = on;
    c.profile = hookProfile_;
    ipc::sendCommand(pid, c);
    if (auto st = ipc::readStatus(pid)) applyFullscreen(pid, st->process, on);
    runningAt_ = Clock::now() - std::chrono::milliseconds(600);
}

void App::applyFullscreen(int windowPid, const std::string& process, bool on) {
    if (on) {
        const auto& prof = config_.resolve(process, hookProfile_ == "auto" ? nullptr : hookProfile_.c_str());
        if (!layerUpscales(prof.scaling) || !prof.fullscreenOnHook) return;
        probe_->setFullscreen(windowPid, true);
        fullscreened_.insert(windowPid);
    } else if (fullscreened_.erase(windowPid)) {
        probe_->setFullscreen(windowPid, false);
    }
}

void App::frame() {
    const auto now = Clock::now();
    updateTheme(config_.theme, config_.accent);
    if (savePending_ && now >= saveAt_) saveNow();
    autoUpdate();
    probe_->tick();
    if (countdown_ > 0 && now >= nextTick_) {
        if (--countdown_ > 0) {
            nextTick_ = now + std::chrono::seconds(1);
            setStatus(fmt("Click your game window now. Hooking the focused window in %d s...", countdown_), false);
        } else {
            probing_ = true;
            probe_->start();
        }
    }
    if (probing_) {
        std::optional<WindowInfo> found;
        std::string err;
        if (probe_->poll(found, err)) {
            probing_ = false;
            if (found) finishHook(*found);
            else setStatus("Couldn't find the focused window: " + err + ". Pick the game from the list below instead.", true);
        }
    }
    if (now - runningAt_ > std::chrono::seconds(1)) refreshRunning();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::Begin("##root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove |
                                        ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings |
                                        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    header();
    const float s = scale();
    const float statusH = ImGui::GetFrameHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(32 * s, 26 * s));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, col::bg);
    ImGui::BeginChild("##page", ImVec2(0, -statusH), ImGuiChildFlags_AlwaysUseWindowPadding);
    if (page_ != shownPage_) {
        ImGui::SetScrollY(0.0f);
        shownPage_ = page_;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(14 * s, 16 * s));
    switch (page_) {
        case 0: homePage(); break;
        case 1: gamesPage(); break;
        case 2: gpusPage(); break;
        case 3: overlayPage(); break;
        default: settingsPage(); break;
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    statusBar();
    ImGui::End();
}

void App::header() {
    const float s = scale();
    const float h = 62 * s;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetWindowPos();
    const ImVec2 b(a.x + ImGui::GetWindowWidth(), a.y + h);
    dl->AddRectFilledMultiColor(a, b, col::header, col::headerEnd, col::headerEnd, col::header);
    dl->AddLine(ImVec2(a.x, b.y - 1), ImVec2(b.x, b.y - 1), col::border);

    ImGui::SetCursorScreenPos(ImVec2(a.x + 24 * s, a.y + 16 * s));
    logo("LiquidFrames");
    ImGui::SameLine(0, 34 * s);
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, a.y + 13 * s));
    const char* tabs[] = {"Home", "Games", "GPUs", "Overlay", "Settings"};
    float x = ImGui::GetCursorScreenPos().x;
    for (int i = 0; i < 5; ++i) {
        ImGui::SetCursorScreenPos(ImVec2(x, a.y + 13 * s));
        if (pillTab(tabs[i], page_ == i)) page_ = i;
        x = ImGui::GetItemRectMax().x + 6 * s;
    }
    const char* ver = "v" LIQUIDFRAMES_VERSION;
    ImGui::PushFont(fonts().bold, std::round(12.5f * s));
    const float tagW = ImGui::CalcTextSize("Syluxium Motion").x + 22 * s;
    ImGui::PopFont();
    const float verW = ImGui::CalcTextSize(ver).x;
    ImGui::SetCursorScreenPos(ImVec2(b.x - 24 * s - verW - 12 * s - tagW, a.y + 17 * s));
    engineTag("Syluxium Motion");
    ImGui::SameLine(0, 12 * s);
    ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, a.y + 21 * s));
    const ImVec2 verPos = ImGui::GetCursorScreenPos();
    const bool verHovered = ImGui::IsMouseHoveringRect(verPos, ImVec2(verPos.x + verW, verPos.y + ImGui::GetTextLineHeight()));
    ImGui::PushStyleColor(ImGuiCol_Text, verHovered ? col::link : col::faint);
    ImGui::TextUnformatted(ver);
    ImGui::PopStyleColor();
    if (verHovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        ImGui::SetTooltip("About LiquidFrames");
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) showAbout();
    }
    ImGui::SetCursorScreenPos(ImVec2(a.x, b.y));
}

void App::statusBar() {
    const float s = scale();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 b(ImGui::GetWindowPos().x + ImGui::GetWindowWidth(), ImGui::GetWindowPos().y + ImGui::GetWindowHeight());
    const ImVec2 a(ImGui::GetWindowPos().x, b.y - ImGui::GetFrameHeight());
    dl->AddRectFilled(a, b, col::statusBg);
    dl->AddLine(a, ImVec2(b.x, a.y), col::statusLine);
    const std::string left = "Config: " + prettyPath(defaultConfigPath().string());
    const std::string right = !saveError_.empty() ? "Save failed: " + saveError_ : savedOnce_ ? "Saved" : "";
    const float ty = a.y + (b.y - a.y - ImGui::GetTextLineHeight()) * 0.5f;
    dl->AddText(ImVec2(a.x + 10 * s, ty), col::faint, left.c_str());
    dl->AddText(ImVec2(b.x - 10 * s - ImGui::CalcTextSize(right.c_str()).x, ty),
                saveError_.empty() ? col::faint : col::bad, right.c_str());
}

void App::homePage() {
    updateNotice();
    updateDialog();
    const float s = scale();
    beginHero("##hero");
    const float orb = 160;
    const float rowX = ImGui::GetCursorPosX(), rowW = ImGui::GetContentRegionAvail().x;
    const float leftW = rowW - orb * s - 30 * s;
    ImGui::BeginGroup();
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + leftW);
    ImGui::PushFont(fonts().bold, std::round(30.0f * s));
    ImGui::TextUnformatted("Make a game smoother");
    ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_Text, col::bodyText);
    ImGui::PushFont(fonts().regular, std::round(16.0f * s));
    ImGui::TextWrapped("Press Start, then click the game's window. When the countdown ends, Syluxium Motion starts "
                       "generating frames in that game.");
    ImGui::PopFont();
    ImGui::PopStyleColor();
    ImGui::Dummy(ImVec2(0, 2 * s));
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Profile");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(250 * s);
    const std::string shown = hookProfile_ == "auto" ? "Auto (match the game, else Default)" : hookProfile_;
    if (ImGui::BeginCombo("##profile", shown.c_str())) {
        if (ImGui::Selectable("Auto (match the game, else Default)", hookProfile_ == "auto")) hookProfile_ = "auto";
        if (ImGui::Selectable("Default", hookProfile_ == "Default")) hookProfile_ = "Default";
        for (const auto& g : config_.games)
            if (ImGui::Selectable(g.name.c_str(), hookProfile_ == g.name)) hookProfile_ = g.name;
        ImGui::EndCombo();
    }
    ImGui::SameLine(0, 18 * s);
    ImGui::TextUnformatted("Countdown");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(110 * s);
    int delay = config_.hookDelaySeconds;
    if (ImGui::InputInt("##delay", &delay, 1, 5)) {
        config_.hookDelaySeconds = std::clamp(delay, 1, 60);
        edited();
    }
    ImGui::SameLine();
    ImGui::TextUnformatted("s");
    if (!status_.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, statusError_ ? col::bad : col::cardTitle);
        ImGui::TextWrapped("%s", status_.c_str());
        ImGui::PopStyleColor();
    }
    std::string setup;
    if (!layer_.installed && !layer_.systemInstalled) setup = "The LiquidFrames layer isn't set up yet.";
    else if (layer_.installed && !layer_.installedClickToHook)
        setup = "The layer is in launch-option mode: only games started with LIQUIDFRAMES=1 can be hooked.";
    else if (layer_.installed && !layer_.pointsToThisBuild && !layer_.libraryPath.empty())
        setup = "The layer was set up from another copy of LiquidFrames.";
    if (!setup.empty()) {
        hint((setup + " Games started after setup can be hooked.").c_str());
        if (primaryButton("Set up click to hook")) {
            config_.hookMode = HookMode::Click;
            edited();
            std::string err;
            if (!installLayer(true, &err)) setStatus(err, true);
            refreshLayer();
        }
    }
    ImGui::PopTextWrapPos();
    ImGui::EndGroup();
    ImGui::SameLine(rowX + rowW - orb * s);
    const float groupH = ImGui::GetItemRectSize().y;
    if (groupH > orb * s) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + (groupH - orb * s) * 0.5f);
    const std::string orbLabel = probing_ ? "..." : countdown_ > 0 ? std::to_string(countdown_) : "Start";
    if (bigRoundButton((orbLabel + "##orb").c_str(), orb, !probing_)) {
        if (countdown_ > 0) {
            countdown_ = 0;
            setStatus("Cancelled.", false);
        } else {
            startHook();
        }
    }
    endHero();

    runningGames();

    if (ImGui::BeginTable("##tiles", 3, ImGuiTableFlags_SizingStretchSame, ImVec2(0, 0))) {
        ImGui::TableNextColumn();
        beginCard("##engine", "Engine", col::tile, 18);
        bool canRun = false;
        for (const auto& g : gpus_) canRun = canRun || g.canRunFrameGen();
        badge(canRun ? "Ready" : "No suitable GPU", canRun ? Status::Good : Status::Bad);
        const auto& d = config_.defaults;
        hint("Syluxium Motion, built in.");
        hint(d.adaptive ? (d.fpsLimit > 0 ? fmt("Default: adaptive, up to %d fps", d.fpsLimit) : std::string("Default: adaptive, matches the display")).c_str()
                        : fmt("Default: %dx fixed", d.multiplier).c_str());
        endCard();

        ImGui::TableNextColumn();
        beginCard("##layer", "Click to hook", col::tile, 18);
        if (layer_.installed && layer_.pointsToThisBuild) {
            badge("Ready", Status::Good);
            hint(layer_.installedClickToHook ? "Games started from now on can be hooked."
                                             : "Launch option mode: LIQUIDFRAMES=1 %command%");
        } else if (layer_.systemInstalled && !layer_.installed) {
            badge("Ready (system)", Status::Good);
            hint("Installed by a package.");
        } else {
            badge(layer_.installed ? "Other copy" : "Not set up", Status::Warn);
            hint(layer_.libraryPath.empty() ? "The layer wasn't found next to the app."
                 : layer_.installed         ? "Set up from a different copy of LiquidFrames."
                                            : "One click, per user, no root.");
            if (!layer_.libraryPath.empty() && primaryButton(layer_.installed ? "Use this copy" : "Set up")) {
                std::string err;
                installLayer(config_.hookMode == HookMode::Click, &err);
                refreshLayer();
            }
        }
        endCard();

        ImGui::TableNextColumn();
        beginCard("##gpus", "GPUs", col::tile, 18);
        if (gpus_.empty()) {
            badge("None", Status::Bad);
            hint(gpuError_.c_str());
        } else {
            int share = 0;
            for (const auto& g : gpus_) share += g.canShareAcrossGpus();
            badge(gpus_.size() > 1 && share > 1 ? "Dual-GPU ready"
                                                : fmt("%zu GPU%s", gpus_.size(), gpus_.size() == 1 ? "" : "s").c_str(),
                  Status::Good);
            for (const auto& g : gpus_) hint(shortGpuName(g.name).c_str());
        }
        endCard();
        ImGui::EndTable();
    }

    beginCard("##how", "How it works");
    if (ImGui::BeginTable("##steps", 3, ImGuiTableFlags_SizingStretchSame)) {
        const char* titles[] = {"Set up once", "Start your game", "Press Start, click the game"};
        const char* texts[] = {"Click to hook installs a small Vulkan layer for your user. No root, nothing else to install.",
                               "Vulkan, DXVK and VKD3D-Proton games: most Steam and Proton games.",
                               "Syluxium Motion adds frames in between the real ones. Adaptive mode fills your display's "
                               "refresh rate."};
        for (int i = 0; i < 3; ++i) {
            ImGui::TableNextColumn();
            stepNumber(i + 1);
            ImGui::SameLine(0, 12 * s);
            ImGui::BeginGroup();
            textBold(titles[i]);
            hint(texts[i]);
            ImGui::EndGroup();
        }
        ImGui::EndTable();
    }
    const size_t n = config_.games.size();
    hint(n == 0 ? "Every game uses the Default profile. Add games under Games to tune them one by one."
                : fmt("%zu game%s with %s own settings under Games.", n, n == 1 ? "" : "s", n == 1 ? "its" : "their").c_str());
    endCard();
}

void App::runningGames() {
    beginCard("##running", "Running games");
    if (running_.empty()) {
        hint("No games with LiquidFrames are running yet. Vulkan, DXVK and VKD3D-Proton games pick it up when they "
             "start, once click to hook is set up.");
    } else if (ImGui::BeginTable("##run", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit |
                                                 ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn("Program", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("PID");
        ImGui::TableSetupColumn("Size");
        ImGui::TableSetupColumn("State");
        ImGui::TableSetupColumn("FPS");
        ImGui::TableSetupColumn("Upscaling");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();
        for (const auto& l : running_) {
            ImGui::PushID(l.pid);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(l.process.c_str());
            if (!l.note.empty()) tooltip(l.note.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%d", l.pid);
            ImGui::TableNextColumn();
            if (l.width) ImGui::Text("%ux%u", l.width, l.height);
            else ImGui::TextDisabled("-");
            ImGui::TableNextColumn();
            const ImU32 c = !l.note.empty() ? col::warn : l.active ? col::good : col::muted;
            ImGui::PushStyleColor(ImGuiCol_Text, c);
            if (l.active) ImGui::Text("Hooked - %s", l.profile.c_str());
            else ImGui::TextUnformatted(l.note.empty() ? "Idle" : "Idle - problem");
            ImGui::PopStyleColor();
            if (!l.note.empty()) tooltip(l.note.c_str());
            ImGui::TableNextColumn();
            if (l.active && l.fps > 0) {
                if (l.outputFps > l.fps * 1.2) ImGui::Text("%.0f -> %.0f", l.fps, l.outputFps);
                else ImGui::Text("%.0f", l.fps);
                tooltip("Game frames per second -> frames shown, including generated frames");
            } else {
                ImGui::TextDisabled("-");
            }
            ImGui::TableNextColumn();
            if (!l.upscaling.empty()) {
                ImGui::TextUnformatted(l.upscaling.c_str());
                tooltip(l.upscaling.find("in use") != std::string::npos
                            ? "The game upscales with its own upscaler and shares its data with LiquidFrames"
                        : l.upscaling.find("unknown") != std::string::npos
                            ? "The game has this upscaler; LiquidFrames cannot see from outside whether it is switched on"
                            : "The game renders below the window size, so LiquidFrames upscales it");
            } else {
                ImGui::TextDisabled("-");
            }
            ImGui::TableNextColumn();
            if (l.active ? button("Unhook") : primaryButton("Hook")) hook(l.pid, !l.active);
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    endCard();
}

void App::gamesPage() {
    const float s = scale();
    heading("Games");
    hint("Each game can have its own settings. Games without a profile use Default. Changes are saved automatically "
         "and apply the next time you hook the game (or start it).");

    const float listW = 270 * s;
    ImGui::BeginGroup();
    beginCard("##list", nullptr, col::listBg, 10, 270);
    if (ImGui::Selectable("Default (all games)", selected_ == 0, 0, ImVec2(listW - 20 * s, 0))) { selected_ = 0; loadEditor(); }
    for (int i = 0; i < int(config_.games.size()); ++i) {
        ImGui::PushID(i);
        if (ImGui::Selectable(config_.games[size_t(i)].name.c_str(), selected_ == i + 1, 0, ImVec2(listW - 20 * s, 0))) {
            selected_ = i + 1;
            loadEditor();
        }
        ImGui::PopID();
    }
    ImGui::Dummy(ImVec2(listW - 20 * s, 8 * s));
    endCard();
    if (primaryButton("Add game")) {
        openNewProfile_ = true;
        newName_[0] = newExe_[0] = 0;
        runningExes_.clear();
        for (const auto& l : ipc::listLayers())
            if (!l.process.empty() && std::find(runningExes_.begin(), runningExes_.end(), l.process) == runningExes_.end())
                runningExes_.push_back(l.process);
        std::sort(runningExes_.begin(), runningExes_.end());
    }
    ImGui::SameLine();
    if (button("Duplicate")) {
        Profile copy = *current();
        copy.name += " (copy)";
        if (selected_ == 0) copy.match.clear();
        config_.games.push_back(copy);
        selected_ = int(config_.games.size());
        loadEditor();
        edited();
    }
    ImGui::SameLine();
    if (button("Remove", selected_ > 0)) {
        if (const Profile& gone = config_.games[size_t(selected_ - 1)]; !gone.gameFolder.empty()) {
            std::string ignored;
            gamefiles::remove(gone.gameFolder, gamefiles::bundle(), &ignored);
        }
        config_.games.erase(config_.games.begin() + (selected_ - 1));
        selected_ = std::min(selected_, int(config_.games.size()));
        loadEditor();
        edited();
    }
    ImGui::EndGroup();
    if (ImGui::GetItemRectSize().x < listW) {}
    ImGui::SameLine(listW + 50 * s);

    ImGui::BeginGroup();
    Profile* p = current();
    const bool isDefault = p == &config_.defaults;
    const float labelW = 190;
    const float ctrlW = std::max(200.0f * s, ImGui::GetContentRegionAvail().x - labelW * s - 40 * s);
    if (!isDefault) {
        beginCard("##ident", "Game");
        label("Name", labelW);
        ImGui::SetNextItemWidth(ctrlW);
        if (ImGui::InputText("##name", nameBuf_, sizeof nameBuf_, ImGuiInputTextFlags_EnterReturnsTrue) ||
            ImGui::IsItemDeactivatedAfterEdit()) storeIdentity();
        label("Executables", labelW);
        ImGui::SetNextItemWidth(ctrlW);
        if (ImGui::InputText("##match", matchBuf_, sizeof matchBuf_, ImGuiInputTextFlags_EnterReturnsTrue) ||
            ImGui::IsItemDeactivatedAfterEdit()) storeIdentity();
        hint("Comma-separated. Proton games match their Windows .exe name; native games their Linux binary name.");
        endCard();
    }

    beginCard("##fg", "Frame generation");
    bool changed = false;
    changed |= checkbox("Generate frames", &p->frameGen);
    ImGui::BeginDisabled(!p->frameGen);
    ImGui::BeginDisabled(p->adaptive);
    label("Multiplier", labelW);
    ImGui::SetNextItemWidth(ctrlW);
    if (ImGui::BeginCombo("##mult", fmt("%dx  (%d generated per real frame)", p->multiplier, p->multiplier - 1).c_str())) {
        for (int m = 2; m <= 8; ++m)
            if (ImGui::Selectable(fmt("%dx  (%d generated per real frame)", m, m - 1).c_str(), p->multiplier == m)) {
                p->multiplier = m;
                changed = true;
            }
        ImGui::EndCombo();
    }
    changed |= checkbox("Keep the game's frame rate even", &p->limitGame);
    tooltip("Limits the game to your display's refresh rate divided by the multiplier (for example 50 fps for 2x on "
            "100 Hz), so real frames arrive evenly and every one gets the same number of generated frames. Lower "
            "latency too, because the game doesn't run ahead. Fixed mode only.");
    ImGui::EndDisabled();
    changed |= checkbox("Adaptive: generate up to a frame rate", &p->adaptive);
    ImGui::BeginDisabled(!p->adaptive);
    label("Frame rate limit", labelW);
    if (sliderInt("##fpslimit", &p->fpsLimit, 0, 500, p->fpsLimit == 0 ? "Match display" : "%d fps", ctrlW)) changed = true;
    label("Real frames only below", labelW);
    int minFps = int(std::lround(p->minBaseFps));
    if (sliderInt("##minfps", &minFps, 0, 120, minFps == 0 ? "Off" : "%d fps", ctrlW)) {
        p->minBaseFps = minFps;
        changed = true;
    }
    ImGui::EndDisabled();
    hint("Adaptive generates frames up to the limit you set, or as many as your display shows with Match display "
         "(2.5x, 3.2x...), and times each one to when it's shown. Above your display's refresh rate, frames are shown "
         "without waiting for V-Sync.");
    label("Flow scale", labelW);
    int flow = int(std::lround(p->flowScale * 100));
    if (sliderInt("##flow", &flow, 25, 100, "%d%%", ctrlW)) {
        p->flowScale = flow / 100.0;
        changed = true;
    }
    hint("Lower flow scale is faster; 50-75% suits 1440p and 4K.");
    changed |= checkbox("Performance mode (faster motion estimation, for weaker GPUs)", &p->performanceMode);
    changed |= checkbox("Best quality (uses more GPU time)", &p->bestQuality);
    tooltip("A small trained model refines every generated frame: about 9% less error on recorded test clips, for "
            "about 1.5 to 2 ms more GPU time per frame at 1080p on an RX 7700 XT. Used for 8-bit pictures, not HDR.");
    changed |= checkbox("Treat the picture as HDR", &p->hdr);
    tooltip("HDR games are recognised by themselves. Tick this for a game whose HDR picture looks wrong with frame generation: LiquidFrames then handles its picture as HDR.");
    ImGui::EndDisabled();
    label("Present mode", labelW);
    ImGui::SetNextItemWidth(ctrlW);
    if (ImGui::BeginCombo("##present", std::string(displayName(p->presentMode)).c_str())) {
        for (auto m : kPresentModes)
            if (ImGui::Selectable(std::string(displayName(m)).c_str(), p->presentMode == m)) {
                p->presentMode = m;
                changed = true;
            }
        ImGui::EndCombo();
    }
    ImGui::BeginDisabled(!p->frameGen);
    changed |= checkbox("Low latency (the game waits for the GPU each frame)", &p->lowLatency);
    tooltip("When the GPU is the bottleneck, a game can queue up frames ahead of the GPU, and what you do shows up "
            "late. With this on, the game starts its next frame only after the GPU has finished the last one: less lag, "
            "and frame generation keeps up. Applies when frames are generated on the same GPU as the game. Turn it off only "
            "if a game runs slower with it.");
    ImGui::EndDisabled();
    ImGui::BeginDisabled(!p->frameGen);
    label("Frame gen GPU", labelW);
    ImGui::SetNextItemWidth(ctrlW);
    auto gpuLabel = [&](const std::string& uuid) -> std::string {
        if (uuid.empty()) return "Same GPU as the game";
        for (const auto& g : gpus_)
            if (g.uuidString() == uuid) return shortGpuName(g.name);
        return uuid + " (not present)";
    };
    if (ImGui::BeginCombo("##fggpu", gpuLabel(p->frameGenGpu).c_str())) {
        if (ImGui::Selectable("Same GPU as the game", p->frameGenGpu.empty())) {
            p->frameGenGpu.clear();
            p->frameGenGpuModel.clear();
            changed = true;
        }
        for (const auto& g : gpus_) {
            const std::string u = g.uuidString();
            if (ImGui::Selectable((shortGpuName(g.name) + "##" + u).c_str(), p->frameGenGpu == u)) {
                p->frameGenGpu = u;
                p->frameGenGpuModel = gpuModel({u, g.vendorId, g.deviceId, g.name});
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    if (!p->frameGenGpu.empty()) {
        changed |= checkbox("My monitor is connected to the frame generation GPU", &p->displayOnFrameGenGpu);
        hint("Dual-GPU: the game renders on its GPU and this one generates the frames. With the monitor on this GPU, it "
             "shows them too and nothing goes back over PCIe.");
    } else {
        hint("Frame generation runs on the GPU that renders the game.");
    }
    ImGui::EndDisabled();
    endCard();

    beginCard("##scale", "Upscaling");
    label("Scaler", labelW);
    ImGui::SetNextItemWidth(ctrlW);
    if (ImGui::BeginCombo("##scaler", std::string(displayName(p->scaling)).c_str())) {
        for (auto m : kScalingModes) {
            if (m == ScalingMode::Fsr31Xess && isDefault) continue;
            if (ImGui::Selectable(std::string(displayName(m)).c_str(), p->scaling == m)) {
                if (m == ScalingMode::Fsr31Xess && p->scaling != m) {
                    pendingFsr_ = selected_;
                    openFsrWarning_ = true;
                } else {
                    p->scaling = m;
                    changed = true;
                    gameFilesAt_ = {};
                }
            }
        }
        ImGui::EndCombo();
    }
    if (p->scaling == ScalingMode::Fsr31Xess) {
        ImGui::PushStyleColor(ImGuiCol_Text, col::warnStrong);
        ImGui::TextWrapped("Changes files in the game's folder. Games with anti-cheat may see that as cheating.");
        ImGui::PopStyleColor();
        const auto it = gameFiles_.find(p->name);
        if (it != gameFiles_.end() && !it->second.first.empty()) {
            if (it->second.second) ImGui::PushStyleColor(ImGuiCol_Text, col::bad);
            hint(it->second.first.c_str());
            if (it->second.second) ImGui::PopStyleColor();
        }
    }
    ImGui::BeginDisabled(!layerUpscales(p->scaling));
    label("Render resolution", labelW);
    int rs = int(std::lround(p->renderScale * 100));
    if (sliderInt("##rs", &rs, 33, 100, "%d%%", ctrlW)) { p->renderScale = rs / 100.0; changed = true; }
    ImGui::BeginDisabled(p->scaling != ScalingMode::FSR1);
    label("Sharpness", labelW);
    int sh = int(std::lround(p->sharpness * 100));
    if (sliderInt("##sharp", &sh, 0, 100, "%d%%", ctrlW)) { p->sharpness = sh / 100.0; changed = true; }
    ImGui::EndDisabled();
    changed |= checkbox("Make the game fullscreen when hooked", &p->fullscreenOnHook);
    ImGui::EndDisabled();
    hint("When hooked, the game renders at the render resolution and is upscaled to the full window. Set the game "
         "itself to windowed or borderless. Integer and nearest neighbor suit pixel-art games. In games that offer "
         "XeSS, AMD FSR 3.1 can run in its place: choose it here, then XeSS in the game's settings.");
    endCard();

    beginCard("##compat", "Compatibility");
    label("Report GPU as", labelW);
    ImGui::SetNextItemWidth(ctrlW);
    {
        const auto current = parseReportedGpu(p->reportGpu);
        const std::string shown = current ? current->name : "The real GPU (no change)";
        if (ImGui::BeginCombo("##reportgpu", shown.c_str())) {
            if (ImGui::Selectable("The real GPU (no change)", !current)) { p->reportGpu.clear(); changed = true; }
            uint32_t lastVendor = 0;
            for (const auto& g : reportedGpuList()) {
                if (g.vendor != lastVendor) {
                    ImGui::SeparatorText(vendorName(g.vendor));
                    lastVendor = g.vendor;
                }
                const bool sel = current && current->vendor == g.vendor && current->device == g.device;
                if (ImGui::Selectable((g.name + "##" + reportedGpuSpec(g)).c_str(), sel)) {
                    p->reportGpu = reportedGpuSpec(g);
                    changed = true;
                }
            }
            ImGui::EndCombo();
        }
    }
    hint("For games that refuse to start on GPUs they don't list as supported: the game is told it runs on the "
         "GPU chosen here. Your own GPU still does the work, so it can't add features the game really needs. "
         "Applies when the game starts. Same-brand choices are the safest.");
    endCard();

    beginCard("##launch", "Steam launch option");
    const std::string opt = isDefault ? "LIQUIDFRAMES=1 %command%"
                                      : "LIQUIDFRAMES=1 LIQUIDFRAMES_PROFILE=\"" + p->name + "\" %command%";
    hint("Instead of hooking from Home, start the game with frame generation on:");
    ImGui::PushStyleColor(ImGuiCol_Text, col::cardTitle);
    ImGui::TextUnformatted(opt.c_str());
    ImGui::PopStyleColor();
    ImGui::SameLine();
    if (button("Copy")) ImGui::SetClipboardText(opt.c_str());
    endCard();
    if (changed) edited();
    ImGui::EndGroup();

    newProfilePopup();
    fsrWarningPopup();
}

void App::newProfilePopup() {
    const float s = scale();
    if (openNewProfile_) {
        ImGui::OpenPopup("New game");
        openNewProfile_ = false;
    }
    ImGui::SetNextWindowSize(ImVec2(520 * s, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22 * s, 20 * s));
    if (ImGui::BeginPopupModal("New game", nullptr, ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoTitleBar)) {
        cardTitle("New game");
        ImGui::SetNextItemWidth(-1);
        ImGui::BeginDisabled(runningExes_.empty());
        if (ImGui::BeginCombo("##running", runningExes_.empty() ? "No game is running" : "Pick a running game...")) {
            for (const auto& e : runningExes_)
                if (ImGui::Selectable(e.c_str())) {
                    const std::string& exe = e;
                    std::snprintf(newExe_, sizeof newExe_, "%s", exe.c_str());
                    if (!newName_[0]) {
                        std::string n = exe;
                        if (n.size() > 4 && toLower(n.substr(n.size() - 4)) == ".exe") n.resize(n.size() - 4);
                        std::snprintf(newName_, sizeof newName_, "%s", n.c_str());
                    }
                }
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##nn", "Profile name, e.g. Elden Ring", newName_, sizeof newName_);
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##ne", "Executable, e.g. eldenring.exe", newExe_, sizeof newExe_);
        hint("The list shows running Vulkan games only (not folders or files). Start the game first to pick it, or type "
             "its name: Proton games match their Windows .exe name, native games the Linux binary name.");
        const bool ok = newName_[0] && std::string(newName_) != "Default" && !config_.findGame(newName_);
        if (primaryButton("Add", ok)) {
            Profile p = config_.defaults;
            p.name = newName_;
            p.match.clear();
            if (newExe_[0]) p.match.push_back(newExe_);
            config_.games.push_back(p);
            selected_ = int(config_.games.size());
            loadEditor();
            edited();
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

void App::gpusPage() {
    heading("GPUs");
    hint("Every Vulkan GPU in the system. Frame generation needs external memory and semaphores; dual-GPU frame "
         "generation also needs host memory import on both GPUs.");
    if (gpus_.empty()) hint(("No Vulkan GPU found: " + gpuError_).c_str());
    else if (gpus_.size() == 1) hint("One GPU found. Frame generation runs on it alongside the game.");
    else hint(fmt("%zu GPUs found. Pick the frame generation GPU per game under Games.", gpus_.size()).c_str());
    for (const auto& card : pciGpus()) {
        const bool listed = std::any_of(gpus_.begin(), gpus_.end(), [&](const GpuInfo& g) { return g.pciAddress == card.address; });
        if (listed || gpus_.empty()) continue;
        ImGui::PushStyleColor(ImGuiCol_Text, col::warnStrong);
        ImGui::TextWrapped("%s", (pciGpuName(card) + " at " + card.address + " is installed but has no Vulkan driver, so it "
                                  "isn't listed and can't generate frames. " +
                                  (card.kernelDriver == "vfio-pci" ? "It is reserved for a virtual machine."
                                   : card.vendorId == 0x10de ? "Install NVIDIA's driver for it."
                                   : "Install Mesa's Vulkan driver for it (often named vulkan-radeon or vulkan-intel).")).c_str());
        ImGui::PopStyleColor();
    }

    beginCard("##gputable");
    if (ImGui::BeginTable("##g", 9, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit | ImGuiTableFlags_PadOuterX)) {
        for (const char* h : {"GPU", "Vendor", "Type", "Driver", "Memory", "PCI", "FP16", "Frame gen", "Dual-GPU"})
            ImGui::TableSetupColumn(h, std::strcmp(h, "GPU") == 0 ? ImGuiTableColumnFlags_WidthStretch : 0);
        ImGui::TableHeadersRow();
        auto yesNo = [](bool v) {
            ImGui::PushStyleColor(ImGuiCol_Text, v ? col::good : col::bad);
            ImGui::TextUnformatted(v ? "Yes" : "No");
            ImGui::PopStyleColor();
        };
        for (const auto& g : gpus_) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn(); ImGui::TextUnformatted(shortGpuName(g.name).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(std::string(vendorName(g.vendor)).c_str());
            ImGui::TableNextColumn(); ImGui::TextUnformatted(std::string(typeName(g.type)).c_str());
            ImGui::TableNextColumn(); ImGui::Text("%s %s", g.driverName.c_str(), g.driverVersion.c_str());
            ImGui::TableNextColumn(); ImGui::Text("%.1f GiB", double(g.localMemoryBytes) / (1024.0 * 1024.0 * 1024.0));
            ImGui::TableNextColumn(); ImGui::TextUnformatted(g.pciAddress.empty() ? "-" : g.pciAddress.c_str());
            ImGui::TableNextColumn(); yesNo(g.shaderFloat16);
            ImGui::TableNextColumn(); yesNo(g.canRunFrameGen());
            ImGui::TableNextColumn(); yesNo(g.canShareAcrossGpus());
        }
        ImGui::EndTable();
    }
    endCard();

    beginCard("##dualhow", "How dual-GPU frame generation works");
    hint("The game renders on your main GPU. Each finished frame is copied into system RAM that both GPUs can read; the "
         "second GPU generates the in-between frames and sends them back for display. The main GPU only does the "
         "copies, so it keeps its power for the game. Any mix of AMD, NVIDIA and Intel GPUs should work (tested so far: AMD and NVIDIA). If your monitor is "
         "plugged into the second GPU, tick \"My monitor is connected to the frame generation GPU\" in the profile and "
         "that GPU shows the frames itself. Dual-GPU adds about one frame of latency.");
    endCard();
    if (button("Rescan")) refreshGpus();
}

void App::overlayPage() {
    const float s = scale();
    OverlayConfig& o = config_.overlay;
    bool changed = false;
    heading("Overlay");
    hint("A small window on top of your game with the numbers you choose. LiquidFrames draws it as its own window, "
         "not into the game's picture, so it shows while LiquidFrames is open.");
    const float labelW = 210;
    const float ctrlW = std::max(200.0f * s, ImGui::GetContentRegionAvail().x - labelW * s - 40 * s);
    auto color = [&](const char* id, std::string& value, uint32_t fallback) {
        const uint32_t rgb = overlay::parseColor(value, fallback);
        float c[3] = {float((rgb >> 16) & 255) / 255.0f, float((rgb >> 8) & 255) / 255.0f, float(rgb & 255) / 255.0f};
        if (ImGui::ColorEdit3(id, c, ImGuiColorEditFlags_NoInputs)) {
            const auto ch = [](float v) { return uint32_t(std::clamp(std::lround(v * 255.0f), 0L, 255L)); };
            value = overlay::formatColor((ch(c[0]) << 16) | (ch(c[1]) << 8) | ch(c[2]));
            changed = true;
        }
    };

    beginCard("##overlayshow", "Show");
    if (!overlay_.problem().empty()) {
        badge("Unavailable", Status::Bad);
        hint(overlay_.problem().c_str());
    }
    changed |= checkbox("Show the overlay over hooked games", &o.enabled);
    changed |= checkbox("Only while the game's window has the keyboard focus", &o.onlyWhenFocused);
    bool preview = overlay_.preview();
    if (checkbox("Preview it now with sample numbers", &preview)) overlay_.setPreview(preview);
    label("Hotkey", labelW);
    if (capturingHotkey_) {
        button("Press a key combination, or Esc to cancel");
        const ImGuiIO& io = ImGui::GetIO();
        for (int k = ImGuiKey_NamedKey_BEGIN; k < ImGuiKey_GamepadStart && capturingHotkey_; ++k) {
            const ImGuiKey key = ImGuiKey(k);
            if (!ImGui::IsKeyPressed(key, false)) continue;
            if (key == ImGuiKey_Escape) {
                capturingHotkey_ = false;
                break;
            }
            if (key >= ImGuiKey_LeftCtrl && key <= ImGuiKey_RightSuper) continue;
            std::string combo;
            if (io.KeyCtrl) combo += "Ctrl+";
            if (io.KeyShift) combo += "Shift+";
            if (io.KeyAlt) combo += "Alt+";
            if (io.KeySuper) combo += "Super+";
            combo += ImGui::GetKeyName(key);
            if (overlay::validHotkey(combo)) {
                o.hotkey = combo;
                changed = true;
                capturingHotkey_ = false;
            }
        }
    } else {
        if (button(o.hotkey.empty() ? "None: click to set one" : (o.hotkey + "##hotkey").c_str())) capturingHotkey_ = true;
        ImGui::SameLine();
        if (button("Clear", !o.hotkey.empty())) {
            o.hotkey.clear();
            changed = true;
        }
    }
    if (!overlay_.hotkeyProblem().empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, col::warnStrong);
        ImGui::TextWrapped("%s", ("The hotkey can't be used: " + overlay_.hotkeyProblem() + ".").c_str());
        ImGui::PopStyleColor();
    }
    hint("The hotkey turns the overlay on and off while you play. It works while a game's window has the keyboard; "
         "games that run as native Wayland windows can't be reached by it.");
    endCard();

    beginCard("##overlayplace", "Place and size");
    if (overlay_.editing()) {
        if (primaryButton("Done moving")) overlay_.setEditing(false);
        hint("The overlay is unlocked: drag it where you want it, scroll over it or drag its bottom right corner to "
             "resize it, and right-click it when you're done.");
    } else {
        if (primaryButton("Move and resize it on screen")) overlay_.setEditing(true);
        hint("Unlocks the overlay so you can drag it with the mouse. While you play it is locked and clicks go "
             "through it to the game.");
    }
    label("Quick positions", labelW);
    static const struct { const char* name; double x, y; } spots[] = {
        {"Top left", 0.015, 0.02},    {"Top", 0.5, 0.02},       {"Top right", 0.985, 0.02},
        {"Bottom left", 0.015, 0.98}, {"Bottom", 0.5, 0.98},    {"Bottom right", 0.985, 0.98}};
    for (size_t i = 0; i < std::size(spots); ++i) {
        if (i) ImGui::SameLine(0, 6 * s);
        if (button(spots[i].name)) {
            o.x = spots[i].x;
            o.y = spots[i].y;
            changed = true;
        }
    }
    label("Text size", labelW);
    changed |= sliderInt("##overlaysize", &o.textSize, 8, 96, "%d px", ctrlW);
    endCard();

    beginCard("##overlayshape", "Shape");
    label("Presets", labelW);
    if (button("List")) { o.columns = 1; o.labels = "left"; changed = true; }
    ImGui::SameLine(0, 6 * s);
    if (button("One line")) { o.columns = 16; o.labels = "left"; changed = true; }
    ImGui::SameLine(0, 6 * s);
    if (button("Tiles")) { o.columns = 2; o.labels = "above"; changed = true; }
    ImGui::SameLine(0, 6 * s);
    if (button("Numbers only")) { o.columns = 1; o.labels = "hidden"; changed = true; }
    label("Columns", labelW);
    changed |= sliderInt("##overlaycols", &o.columns, 1, 16, o.columns == 1 ? "1 (list)" : "%d", ctrlW);
    static const char* const labelModes[][2] = {{"left", "Beside the number"}, {"above", "Above the number"}, {"hidden", "Hidden"}};
    const char* labelMode = labelModes[0][1];
    for (const auto& m : labelModes)
        if (o.labels == m[0]) labelMode = m[1];
    label("Labels", labelW);
    ImGui::SetNextItemWidth(ctrlW);
    if (ImGui::BeginCombo("##overlaylabels", labelMode)) {
        for (const auto& m : labelModes)
            if (ImGui::Selectable(m[1], o.labels == m[0])) {
                o.labels = m[0];
                changed = true;
            }
        ImGui::EndCombo();
    }
    label("Space around the text", labelW);
    changed |= sliderInt("##overlaypad", &o.padding, 0, 80, "%d px", ctrlW);
    label("Space between lines", labelW);
    changed |= sliderInt("##overlayspacing", &o.spacing, 0, 60, "%d px", ctrlW);
    label("Corner roundness", labelW);
    changed |= sliderInt("##overlayradius", &o.radius, 0, 80, o.radius == 0 ? "Square" : "%d px", ctrlW);
    label("Border", labelW);
    changed |= sliderInt("##overlayborder", &o.borderWidth, 0, 12, o.borderWidth == 0 ? "None" : "%d px", ctrlW);
    endCard();

    beginCard("##overlayfont", "Font and colours");
    if (overlayFonts_.empty()) overlayFonts_ = fontFamilies();
    label("Font", labelW);
    ImGui::SetNextItemWidth(ctrlW);
    if (ImGui::BeginCombo("##overlayfont", o.font.empty() ? "System default" : o.font.c_str(), ImGuiComboFlags_HeightLarge)) {
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##fontfilter", "Type to search", fontFilter_, sizeof fontFilter_);
        if (ImGui::Selectable("System default", o.font.empty())) {
            o.font.clear();
            changed = true;
        }
        std::string needle(fontFilter_);
        for (auto& c : needle) c = char(std::tolower(static_cast<unsigned char>(c)));
        for (const auto& family : overlayFonts_) {
            std::string low = family;
            for (auto& c : low) c = char(std::tolower(static_cast<unsigned char>(c)));
            if (!needle.empty() && low.find(needle) == std::string::npos) continue;
            if (ImGui::Selectable(family.c_str(), o.font == family)) {
                o.font = family;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    changed |= checkbox("Bold numbers", &o.boldNumbers);
    ImGui::SameLine(0, 30 * s);
    changed |= checkbox("Shadow behind the text", &o.shadow);
    int opacity = int(std::lround(o.opacity * 100));
    label("Background strength", labelW);
    if (sliderInt("##overlayopacity", &opacity, 0, 100, opacity == 0 ? "Clear" : "%d%%", ctrlW)) {
        o.opacity = opacity / 100.0;
        changed = true;
    }
    label("Colours", labelW);
    color("Numbers", o.textColor, 0xe6f0ff);
    ImGui::SameLine(0, 22 * s);
    color("Labels", o.labelColor, 0x22d3ee);
    ImGui::SameLine(0, 22 * s);
    color("Background##overlaybg", o.backgroundColor, 0x0a1222);
    ImGui::SameLine(0, 22 * s);
    color("Border##overlaybd", o.borderColor, 0x22d3ee);
    hint("Each line can also have its own colour: see below.");
    endCard();

    beginCard("##overlayitems", "What it shows");
    hint("Ticked lines are shown, in this order. Each one can have its own colour and its own label. The GPU lines "
         "give one row for each card in use: the game's card and the frame generation card.");
    auto known = [](const std::string& id) -> const OverlayItem* {
        for (const auto& item : overlayItems())
            if (id == item.id) return &item;
        return nullptr;
    };
    auto describe = [&](const OverlayItem& item, float x) {
        ImGui::SameLine(x);
        ImGui::PushStyleColor(ImGuiCol_Text, col::muted);
        ImGui::TextUnformatted(item.description);
        ImGui::PopStyleColor();
    };
    int moveFrom = -1, moveTo = -1, remove = -1;
    for (int i = 0; i < int(o.items.size()); ++i) {
        OverlayEntry& entry = o.items[size_t(i)];
        const OverlayItem* item = known(entry.id);
        if (!item) continue;
        ImGui::PushID(item->id);
        bool on = true;
        if (checkbox(item->name, &on)) remove = i;
        ImGui::SameLine(220 * s);
        ImGui::BeginDisabled(i == 0);
        if (ImGui::ArrowButton("##up", ImGuiDir_Up)) { moveFrom = i; moveTo = i - 1; }
        ImGui::EndDisabled();
        ImGui::SameLine(0, 4 * s);
        ImGui::BeginDisabled(i + 1 == int(o.items.size()));
        if (ImGui::ArrowButton("##down", ImGuiDir_Down)) { moveFrom = i; moveTo = i + 1; }
        ImGui::EndDisabled();
        ImGui::SameLine(0, 12 * s);
        color("##color", entry.color, overlay::parseColor(o.textColor, 0xe6f0ff));
        ImGui::SameLine(0, 4 * s);
        if (button("Reset", !entry.color.empty())) {
            entry.color.clear();
            changed = true;
        }
        const bool gpuLine = entry.id.rfind("gpu_", 0) == 0;
        if (!gpuLine && entry.id != "text") {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%s", entry.label.c_str());
            ImGui::SameLine(0, 12 * s);
            ImGui::SetNextItemWidth(150 * s);
            if (ImGui::InputTextWithHint("##label", "Own label", buf, sizeof buf)) {
                entry.label = buf;
                changed = true;
            }
        }
        describe(*item, 640 * s);
        ImGui::PopID();
    }
    for (const auto& item : overlayItems()) {
        if (o.shows(item.id)) continue;
        ImGui::PushID(item.id);
        bool on = false;
        if (checkbox(item.name, &on)) {
            o.items.push_back({item.id, "", ""});
            changed = true;
        }
        describe(item, 220 * s);
        ImGui::PopID();
    }
    if (remove >= 0) {
        o.items.erase(o.items.begin() + remove);
        changed = true;
    } else if (moveFrom >= 0) {
        std::swap(o.items[size_t(moveFrom)], o.items[size_t(moveTo)]);
        changed = true;
    }
    label("Your own text", labelW);
    ImGui::SetNextItemWidth(ctrlW);
    if (ImGui::InputText("##overlaytext", overlayText_, sizeof overlayText_)) {
        o.customText = overlayText_;
        changed = true;
    }
    endCard();

    beginCard("##overlaycards", "Graphics cards");
    const auto cards = overlay::knownCards(gpus_);
    if (checkbox("Choose the cards myself", &overlayPickCards_)) {
        o.cards.clear();
        if (overlayPickCards_)
            for (const auto& c : cards)
                if (!c.pci.empty()) o.cards.push_back(c.pci);
        changed = true;
    }
    if (!overlayPickCards_) {
        hint("The GPU lines show the cards in use by themselves: the game's card, the frame generation card and the "
             "card your screens are plugged into.");
    } else {
        for (const auto& c : cards) {
            if (c.pci.empty()) continue;
            auto it = std::find(o.cards.begin(), o.cards.end(), c.pci);
            bool on = it != o.cards.end();
            const std::string text = c.name + (c.display ? "  (screens)" : "") + "##" + c.pci;
            if (checkbox(text.c_str(), &on)) {
                if (on) o.cards.push_back(c.pci);
                else o.cards.erase(it);
                changed = true;
            }
        }
        if (o.cards.empty()) hint("No card is ticked, so the GPU lines are empty.");
    }
    endCard();

    if (changed) edited();
}

void App::appearanceCard() {
    const float s = scale();
    beginCard("##appearance", "Appearance");
    label("Theme", 130);
    ImGui::SetNextItemWidth(220 * s);
    const auto& themes = themeOptions();
    const char* current = themes.front().label;
    for (const auto& t : themes)
        if (config_.theme == t.id) current = t.label;
    if (ImGui::BeginCombo("##theme", current)) {
        for (const auto& t : themes)
            if (ImGui::Selectable(t.label, config_.theme == t.id)) {
                config_.theme = t.id;
                edited();
            }
        ImGui::EndCombo();
    }
    label("Accent colour", 130);
    const float d = 22 * s;
    for (const auto& a : accentOptions()) {
        ImGui::PushID(a.id);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##swatch", ImVec2(d, d))) {
            config_.accent = a.id;
            edited();
        }
        const bool hovered = ImGui::IsItemHovered();
        if (hovered) {
            ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ImGui::SetTooltip("%s", a.label);
        }
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 c(p.x + d * 0.5f, p.y + d * 0.5f);
        const float r = d * 0.5f - 2 * s;
        if (a.a) {
            const int start = dl->VtxBuffer.Size;
            dl->AddCircleFilled(c, r, IM_COL32_WHITE, 32);
            ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, start, dl->VtxBuffer.Size, ImVec2(c.x - r, c.y - r),
                                                          ImVec2(c.x + r, c.y + r), a.a, a.b);
        } else {
            dl->AddCircleFilled(c, r, col::input, 32);
            dl->AddCircle(c, r * 0.55f, col::muted, 24, 1.5f * s);
            dl->AddLine(ImVec2(c.x - r * 0.4f, c.y + r * 0.4f), ImVec2(c.x + r * 0.4f, c.y - r * 0.4f), col::muted, 1.5f * s);
        }
        dl->AddCircle(c, r, config_.accent == a.id ? col::text : (hovered ? col::control : col::border), 32,
                      (config_.accent == a.id ? 2.0f : 1.0f) * s);
        ImGui::PopID();
        ImGui::SameLine(0, 8 * s);
    }
    ImGui::NewLine();
    if (config_.theme == "system") {
        hint("Follows your desktop's light or dark setting and its accent colour, and changes with them while "
             "LiquidFrames is open. On KDE Plasma it uses your colour scheme.");
        const std::string src = systemThemeSource();
        if (!src.empty()) hint(("Now using: " + src + ".").c_str());
    }
    if (config_.accent == "auto")
        hint(config_.theme == "system" ? "Accent: your desktop's accent colour." : "Accent: the theme's own colours.");
    endCard();
}

void App::settingsPage() {
    heading("Settings");
    beginCard("##layerset", "Click to hook");
    hint("Installed per user in ~/.local/share/vulkan/implicit_layer.d (no root). In click-to-hook mode it loads idle "
         "into Vulkan programs and only acts on the one you hook; DISABLE_LIQUIDFRAMES=1 always keeps it out of a "
         "program.");
    if (layer_.installed && layer_.pointsToThisBuild) badge("Installed", Status::Good);
    else if (layer_.installed) badge("Installed from another copy", Status::Warn);
    else if (layer_.systemInstalled) badge("Installed system-wide", Status::Good);
    else badge("Not installed", Status::Warn);
    std::string d = "Manifest: " + prettyPath(layer_.manifestPath.string());
    if (layer_.installed && !layer_.installedLibrary.empty()) d += "\nLibrary: " + prettyPath(layer_.installedLibrary);
    if (layer_.libraryPath.empty()) d += "\nThis copy's layer library was not found next to the app.";
    else if (!layer_.pointsToThisBuild) d += "\nThis copy: " + prettyPath(layer_.libraryPath.string());
    hint(d.c_str());
    label("Hook mode", 130);
    ImGui::SetNextItemWidth(-1);
    const char* modes[] = {"Click to hook: load idle into every Vulkan program",
                           "Launch option only: programs started with LIQUIDFRAMES=1"};
    int mode = config_.hookMode == HookMode::Click ? 0 : 1;
    if (ImGui::Combo("##hookmode", &mode, modes, 2)) {
        config_.hookMode = mode == 0 ? HookMode::Click : HookMode::Launch;
        edited();
        if (layer_.installed) {
            std::string err;
            installLayer(config_.hookMode == HookMode::Click, &err);
            refreshLayer();
        }
    }
    if (primaryButton(layer_.installed && !layer_.pointsToThisBuild ? "Switch to this copy" : "Install",
                      !layer_.libraryPath.empty() && !layer_.pointsToThisBuild)) {
        std::string err;
        installLayer(config_.hookMode == HookMode::Click, &err);
        refreshLayer();
    }
    ImGui::SameLine();
    if (button("Uninstall", layer_.installed)) {
        std::string err;
        uninstallLayer(&err);
        refreshLayer();
    }
    endCard();

    beginCard("##updates", "Updates");
    if (!updates_) {
        hint("This copy was installed by a package and is updated through your system's software updates.");
    } else {
        hint("Once a day LiquidFrames asks liquidframes.syluxium.com for a small file that lists the newest version and "
             "its changes. The request sends nothing about you or your computer. Updates are only installed when they "
             "carry Syluxium Industries' signature, and your settings are kept.");
        if (checkbox("Check for updates", &config_.updateCheck)) {
            edited();
            if (config_.updateCheck && updates_) updates_->start(false);
        }
        ImGui::BeginDisabled(!config_.updateCheck);
        if (radio("Ask me first: show a notice, I click Install", !config_.updateAuto)) { config_.updateAuto = false; edited(); }
        if (radio("Install updates automatically, then offer a restart", config_.updateAuto)) { config_.updateAuto = true; edited(); }
        ImGui::EndDisabled();
        {
            const auto in = update::detectInstallation();
            hint(in.selfUpdatable() ? ("This copy: " + std::string(in.describe()) + " (" + in.target.string() + ").").c_str()
                                    : ("This copy (" + std::string(in.describe()) + ") cannot update itself; new versions come from the download page.").c_str());
        }
        ImGui::SameLine();
        const bool checking = updates_ && updates_->state() == update::State::Checking;
        if (button(checking ? "Checking..." : "Check now", updates_ && !checking)) {
            updateHidden_ = false;
            updates_->start(true);
        }
        if (updates_) {
            switch (updates_->state()) {
                case update::State::UpToDate: hint("You have the newest version."); break;
                case update::State::Available: hint(("LiquidFrames " + updates_->latest().version + " is available; see Home.").c_str()); break;
                case update::State::Failed: hint(("Could not check: " + updates_->error() + ".").c_str()); break;
                default: break;
            }
        }
    }
    endCard();

    appearanceCard();

    beginCard("##report", "Report a problem");
    hint("Makes a short text file for bug reports: versions, graphics cards and drivers, your LiquidFrames settings and "
         "its recent messages. No user name, no files, no game data. For a problem with a game, start that game with "
         "LiquidFrames first, then make the report.");
    if (primaryButton("Create report")) {
        reportError_.clear();
        reportText_ = buildReport();
        reportPath_ = saveReport(reportText_, &reportError_).string();
    }
    if (!reportPath_.empty()) {
        ImGui::SameLine();
        if (button("Copy text")) ImGui::SetClipboardText(reportText_.c_str());
        ImGui::SameLine();
        if (button("Show file")) openExternal(std::filesystem::path(reportPath_).parent_path().string());
        hint(("Saved as " + prettyPath(reportPath_)).c_str());
    }
    if (!reportError_.empty()) hint(reportError_.c_str());
    endCard();

    beginCard("##cfgfile", "Configuration file");
    hint((prettyPath(defaultConfigPath().string()) +
          "\nPlain TOML; the layer reads it when a game starts. Set LIQUIDFRAMES_CONFIG to use another file.").c_str());
    if (button("Open folder")) openExternal(defaultConfigPath().parent_path().string());
    endCard();

    if (scrollToAbout_) {
        ImGui::SetScrollHereY(0.0f);
        scrollToAbout_ = false;
    }
    beginCard("##about", "About");
    textBold("LiquidFrames\u2122 " LIQUIDFRAMES_VERSION);
    hint("Copyright (c) 2026 Syluxium Industries. Free software under the GNU AGPL-3.0-or-later.");
    hint("LiquidFrames is a trademark of Syluxium Industries LLC.");
    hint("Frame generation: Syluxium Motion, our own engine (open source, MIT License).");
    hint("Components under the MIT License: Syluxium Motion, AMD FidelityFX Super Resolution 1 and FSR 3.1, Intel XeSS headers, Dear ImGui, toml11, Vulkan-Headers; "
         "Monocypher under CC0-1.0. "
         "Their licences are in THIRD_PARTY_NOTICES.md.");
    ImGui::Dummy(ImVec2(0, 4));
    if (button("     Support LiquidFrames")) openExternal("https://liquidframes.syluxium.com/support/");
    {
        const ImVec2 r0 = ImGui::GetItemRectMin(), r1 = ImGui::GetItemRectMax();
        const float h = ImGui::GetFontSize() * 0.62f;
        const ImVec2 c(r0.x + ImGui::GetStyle().FramePadding.x + h * 0.6f, (r0.y + r1.y) * 0.5f - h * 0.08f);
        const float rr = h * 0.29f;
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImU32 pink = IM_COL32(0xf4, 0x72, 0xb6, 0xff);
        dl->AddCircleFilled(ImVec2(c.x - rr * 0.95f, c.y - rr * 0.35f), rr, pink, 20);
        dl->AddCircleFilled(ImVec2(c.x + rr * 0.95f, c.y - rr * 0.35f), rr, pink, 20);
        dl->AddTriangleFilled(ImVec2(c.x - rr * 1.9f, c.y - rr * 0.05f), ImVec2(c.x + rr * 1.9f, c.y - rr * 0.05f),
                              ImVec2(c.x, c.y + rr * 2.1f), pink);
    }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("If you like LiquidFrames, you can support its development with any amount.");
    ImGui::SameLine();
    if (button("Help & feedback")) openExternal("https://forum.syluxium.com/");
    ImGui::SameLine();
    if (button("Website")) openExternal("https://liquidframes.syluxium.com/");
    ImGui::SameLine();
    if (button("See changelog")) openExternal("https://liquidframes.syluxium.com/changelog/");
    endCard();
}

}
