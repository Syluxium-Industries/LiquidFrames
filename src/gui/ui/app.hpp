// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later

#pragma once

#include "common/config.hpp"
#include "common/game_files.hpp"
#include "common/hook_ipc.hpp"
#include "common/layer_install.hpp"
#include "desktop/active_window.hpp"
#include "dbus.hpp"
#include "gpu/gpu.hpp"
#include "overlay/overlay.hpp"
#include "update/installer.hpp"
#include "update/update_check.hpp"

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace liquidframes::gui { class Window; }

namespace liquidframes::ui {

using Clock = std::chrono::steady_clock;

class WindowProbe {
public:
    explicit WindowProbe(dbus::Connection* bus) : bus_(bus) {}
    ~WindowProbe();
    void start();
    bool busy() const { return busy_; }
    bool poll(std::optional<WindowInfo>& found, std::string& error);
    void setFullscreen(int pid, bool on);
    void tick();

private:
    bool startKWin();
    void stopKWin();
    dbus::Connection* bus_;
    bool busy_ = false;
    bool kwin_ = false;
    Clock::time_point deadline_{};
    std::string scriptPath_;
    Clock::time_point unloadFullscreenAt_{};
    std::string fullscreenPath_;
};

class App {
public:
    explicit App(gui::Window* window);
    ~App();

    void frame();
    bool quitRequested() const { return quit_; }
    int idleRedrawMs() const;
    void saveNow();

    bool tickOverlay();
    bool overlayEditing() const { return overlay_.editing(); }

    void showPage(int i) { page_ = i; }
    void showAbout() { page_ = 4; scrollToAbout_ = true; }
    void selectGame(int i) { selected_ = i; loadEditor(); }

private:
    void header();
    void statusBar();
    void homePage();
    void gamesPage();
    void gpusPage();
    void overlayPage();
    void settingsPage();
    void appearanceCard();
    void updateNotice();
    void updateDialog();
    void autoUpdate();
    void runningGames();
    void newProfilePopup();
    void fsrWarningPopup();
    void syncGameFiles(bool now = false);

    void edited();
    void refreshLayer() { layer_ = layerStatus(); }
    void refreshGpus();
    void refreshRunning();
    Profile* current();
    void loadEditor();
    void storeIdentity();

    void startHook();
    void finishHook(const WindowInfo& w);
    void hook(int pid, bool on);
    void applyFullscreen(int windowPid, const std::string& process, bool on);
    void setStatus(std::string text, bool error);

    gui::Window* window_;
    dbus::Connection bus_;
    std::unique_ptr<WindowProbe> probe_;
    std::unique_ptr<update::Checker> updates_;
    bool updateHidden_ = false;
    bool scrollToAbout_ = false;
    std::unique_ptr<update::Installer> installer_;
    bool updateOpen_ = false;
    bool autoStarted_ = false;
    bool quit_ = false;

    Config config_;
    std::vector<GpuInfo> gpus_;
    std::string gpuError_;
    LayerStatus layer_;
    std::string saveError_;
    bool savePending_ = false;
    Clock::time_point saveAt_{};
    bool savedOnce_ = false;

    int page_ = 0;
    int shownPage_ = 0;

    std::string hookProfile_ = "auto";
    int countdown_ = 0;
    Clock::time_point nextTick_{};
    bool probing_ = false;
    std::string status_;
    bool statusError_ = false;
    std::vector<ipc::LayerStatus> running_;
    Clock::time_point runningAt_{};
    std::set<int> fullscreened_;
    gamefiles::Bundle bundle_;
    bool bundleRead_ = false;
    std::map<std::string, std::pair<std::string, bool>> gameFiles_;
    std::set<std::string> folderSearched_;
    Clock::time_point gameFilesAt_{};
    int pendingFsr_ = -1;
    bool openFsrWarning_ = false;

    int selected_ = 0;
    char nameBuf_[128] = {};
    char matchBuf_[512] = {};
    bool openNewProfile_ = false;
    char newName_[128] = {};
    char newExe_[256] = {};
    std::vector<std::string> runningExes_;
    std::string reportPath_, reportText_, reportError_;

    overlay::Overlay overlay_;
    bool capturingHotkey_ = false;
    char overlayText_[160] = {};
    std::vector<std::string> overlayFonts_;
    char fontFilter_[64] = {};
    bool overlayPickCards_ = false;
};

}
