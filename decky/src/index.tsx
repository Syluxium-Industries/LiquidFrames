// Copyright (c) 2026 Syluxium Industries
// SPDX-License-Identifier: AGPL-3.0-or-later
import {
  ButtonItem,
  Field,
  PanelSection,
  PanelSectionRow,
  Router,
  SliderField,
  ToggleField,
  staticClasses,
} from "@decky/ui";
import { callable, definePlugin, toaster } from "@decky/api";
import { useEffect, useRef, useState } from "react";
import { FaWater } from "react-icons/fa";

interface Program {
  pid: number;
  process: string;
  app_id: number;
  active: boolean;
  profile: string;
  width: number;
  height: number;
  fps: number;
  output_fps: number;
  latency_ms: number;
  note: string;
  updated: number;
}

interface Status {
  ok: boolean;
  error?: string;
  version?: string;
  layer?: { installed: boolean; click_to_hook: boolean; current: boolean; library_found: boolean };
  hook_mode?: string;
  programs?: Program[];
}

interface Settings {
  process: string;
  profile: string;
  own: boolean;
  frame_gen: boolean;
  multiplier: number;
  adaptive: boolean;
  fps_limit: number;
  flow_scale: number;
  performance_mode: boolean;
  best_quality: boolean;
  low_latency: boolean;
  limit_game: boolean;
}

interface Result {
  ok: boolean;
  error?: string;
  settings?: Settings;
}

type SettingKey = Exclude<keyof Settings, "process" | "profile" | "own">;

const getStatus = callable<[], Status>("status");
const setActive = callable<[pid: number, active: boolean], Result>("set_active");
const getSettings = callable<[process: string], Result>("get_settings");
const setSetting = callable<[process: string, pid: number, key: string, value: boolean | number], Result>("set_setting");
const resetSettings = callable<[process: string, pid: number], Result>("reset_settings");
const installLayer = callable<[], Result>("install_layer");

const LIMITS = [0, 30, 40, 45, 60, 72, 90, 120, 144, 165, 240];

function limitSteps(current: number): number[] {
  return LIMITS.includes(current) || current <= 0 ? LIMITS : [...LIMITS, current].sort((a, b) => a - b);
}

declare const appStore: { GetAppOverviewByAppID?: (id: number) => { display_name?: string } | null } | undefined;

function runningAppId(): number {
  const app = Router.MainRunningApp;
  return app ? Number(app.appid) : 0;
}

function gameName(p: Program): string {
  try {
    const name = p.app_id > 0 ? appStore?.GetAppOverviewByAppID?.(p.app_id)?.display_name : undefined;
    if (name) return name;
  } catch (e) {
    return p.process;
  }
  return p.process;
}

function pickProgram(programs: Program[]): Program | undefined {
  const fromSteam = programs.filter((p) => p.app_id > 0);
  const withWindow = fromSteam.filter((p) => p.width > 0 && p.height > 0);
  const appId = runningAppId();
  if (appId > 0) {
    const forApp = withWindow.find((p) => p.app_id === appId) ?? fromSteam.find((p) => p.app_id === appId);
    if (forApp) return forApp;
  }
  return withWindow[0];
}

function limitIndex(steps: number[], fps: number): number {
  let best = 0;
  steps.forEach((v, i) => {
    if (Math.abs(v - fps) < Math.abs(steps[best] - fps)) best = i;
  });
  return best;
}

function complain(r: Result, what: string) {
  if (!r.ok) toaster.toast({ title: "LiquidFrames", body: `${what}: ${r.error || "failed"}` });
}

function Content() {
  const [status, setStatus] = useState<Status | undefined>();
  const [settings, setSettings] = useState<Settings | undefined>();
  const [busy, setBusy] = useState(false);
  const program = status?.ok && status.programs ? pickProgram(status.programs) : undefined;
  const settingsFor = useRef("");

  useEffect(() => {
    let alive = true;
    const poll = async () => {
      try {
        const s = await getStatus();
        if (alive) setStatus(s);
      } catch (e) {
        if (alive) setStatus({ ok: false, error: String(e) });
      }
    };
    poll();
    const timer = setInterval(poll, 1500);
    return () => {
      alive = false;
      clearInterval(timer);
    };
  }, []);

  useEffect(() => {
    const process = program?.process ?? "";
    settingsFor.current = process;
    if (!process) {
      setSettings(undefined);
      return;
    }
    getSettings(process).then((r) => {
      if (settingsFor.current === process) setSettings(r.ok ? r.settings : undefined);
    });
  }, [program?.process]);

  const change = async (key: SettingKey, value: boolean | number) => {
    if (!program || !settings) return;
    setSettings({ ...settings, [key]: value });
    const r = await setSetting(program.process, program.pid, key, value);
    complain(r, "Setting not saved");
    if (r.settings) setSettings(r.settings);
  };

  if (!status) {
    return (
      <PanelSection>
        <PanelSectionRow>
          <Field label="Loading..." />
        </PanelSectionRow>
      </PanelSection>
    );
  }

  if (!status.ok || !status.layer) {
    return (
      <PanelSection>
        <PanelSectionRow>
          <Field label="LiquidFrames is not answering" description={status.error || ""} />
        </PanelSectionRow>
      </PanelSection>
    );
  }

  if (!status.layer.installed) {
    return (
      <PanelSection title="Set up">
        <PanelSectionRow>
          <Field
            label="LiquidFrames is not set up yet"
            description="Setting up installs a small Vulkan layer for your user. Games started afterwards show up here."
          />
        </PanelSectionRow>
        <PanelSectionRow>
          <ButtonItem
            layout="below"
            disabled={busy}
            onClick={async () => {
              setBusy(true);
              complain(await installLayer(), "Setup failed");
              setStatus(await getStatus());
              setBusy(false);
            }}
          >
            Set up LiquidFrames
          </ButtonItem>
        </PanelSectionRow>
      </PanelSection>
    );
  }

  if (!program) {
    return (
      <PanelSection title="Game">
        <PanelSectionRow>
          <Field
            label="No game with LiquidFrames"
            description={
              status.layer.click_to_hook
                ? "Start a game: Vulkan, DXVK and VKD3D-Proton games show up here. Games that were already running need a restart."
                : "LiquidFrames is in launch-option mode: add LIQUIDFRAMES=1 %command% to the game's launch options."
            }
          />
        </PanelSectionRow>
      </PanelSection>
    );
  }

  const rate =
    program.active && program.fps > 0 ? `${Math.round(program.fps)} fps from the game, ${Math.round(program.output_fps)} shown` : "";
  return (
    <>
      <PanelSection title="Game">
        <PanelSectionRow>
          <Field label={gameName(program)} description={rate || `${program.width}x${program.height}`} />
        </PanelSectionRow>
        <PanelSectionRow>
          <ToggleField
            label="Frame generation"
            description={program.active ? `On, profile ${program.profile}` : "Off in this game"}
            checked={program.active}
            onChange={async (on: boolean) => {
              complain(await setActive(program.pid, on), on ? "Could not turn it on" : "Could not turn it off");
              setStatus(await getStatus());
            }}
          />
        </PanelSectionRow>
        {program.note && (
          <PanelSectionRow>
            <Field label="Note" description={program.note} />
          </PanelSectionRow>
        )}
      </PanelSection>
      {settings && (
        <PanelSection title={settings.own ? `Settings for ${settings.profile}` : "Settings (Default)"}>
          <PanelSectionRow>
            <ToggleField
              label="Adaptive"
              description="Generate frames up to a frame rate"
              checked={settings.adaptive}
              onChange={(v: boolean) => change("adaptive", v)}
            />
          </PanelSectionRow>
          {settings.adaptive ? (
            <PanelSectionRow>
              <SliderField
                label="Frame rate limit"
                description={settings.fps_limit > 0 ? `${settings.fps_limit} fps` : "Match display"}
                value={limitIndex(limitSteps(settings.fps_limit), settings.fps_limit)}
                min={0}
                max={limitSteps(settings.fps_limit).length - 1}
                step={1}
                notchCount={limitSteps(settings.fps_limit).length}
                notchTicksVisible
                onChange={(i: number) => change("fps_limit", limitSteps(settings.fps_limit)[i])}
              />
            </PanelSectionRow>
          ) : (
            <PanelSectionRow>
              <SliderField
                label="Multiplier"
                description={`${settings.multiplier}x (${settings.multiplier - 1} generated per real frame)`}
                value={Math.min(settings.multiplier, 4)}
                min={2}
                max={4}
                step={1}
                notchCount={3}
                notchTicksVisible
                onChange={(v: number) => change("multiplier", v)}
              />
            </PanelSectionRow>
          )}
          <PanelSectionRow>
            <SliderField
              label="Flow scale"
              description="Lower is faster"
              value={settings.flow_scale}
              min={0.25}
              max={1}
              step={0.25}
              notchCount={4}
              notchTicksVisible
              showValue
              onChange={(v: number) => change("flow_scale", v)}
            />
          </PanelSectionRow>
          <PanelSectionRow>
            <ToggleField
              label="Performance mode"
              description="Faster motion estimation, for weaker GPUs"
              checked={settings.performance_mode}
              onChange={(v: boolean) => change("performance_mode", v)}
            />
          </PanelSectionRow>
          <PanelSectionRow>
            <ToggleField
              label="Best quality"
              description="Uses more GPU time"
              checked={settings.best_quality}
              onChange={(v: boolean) => change("best_quality", v)}
            />
          </PanelSectionRow>
          <PanelSectionRow>
            <ToggleField
              label="Low latency"
              description="The game waits for the GPU each frame"
              checked={settings.low_latency}
              onChange={(v: boolean) => change("low_latency", v)}
            />
          </PanelSectionRow>
          {settings.own && (
            <PanelSectionRow>
              <ButtonItem
                layout="below"
                onClick={async () => {
                  const r = await resetSettings(program.process, program.pid);
                  complain(r, "Could not reset");
                  if (r.settings) setSettings(r.settings);
                }}
              >
                Use the Default settings
              </ButtonItem>
            </PanelSectionRow>
          )}
        </PanelSection>
      )}
    </>
  );
}

export default definePlugin(() => ({
  name: "LiquidFrames",
  titleView: <div className={staticClasses.Title}>LiquidFrames</div>,
  content: <Content />,
  icon: <FaWater />,
}));
