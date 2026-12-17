# Copyright (c) 2026 Syluxium Industries
# SPDX-License-Identifier: AGPL-3.0-or-later

import asyncio
import json
import os
import pwd

import decky

SETTING_KEYS = {
    "frame_gen", "multiplier", "adaptive", "fps_limit", "flow_scale",
    "performance_mode", "best_quality", "low_latency", "limit_game",
}


def plugin_dir():
    return getattr(decky, "DECKY_PLUGIN_DIR", "") or os.path.dirname(os.path.abspath(__file__))


def cli_path():
    return os.path.join(plugin_dir(), "bin", "liquidframes-cli")


def user_env():
    name = getattr(decky, "DECKY_USER", "") or ""
    try:
        pw = pwd.getpwnam(name) if name else pwd.getpwuid(os.getuid())
    except KeyError:
        pw = pwd.getpwuid(os.getuid())
    home = getattr(decky, "DECKY_USER_HOME", "") or pw.pw_dir
    env = {
        "HOME": home,
        "USER": pw.pw_name,
        "PATH": "/usr/bin:/bin",
        "LANG": "C.UTF-8",
        "LIQUIDFRAMES_RUN": "1",
    }
    runtime = "/run/user/%d" % pw.pw_uid
    if os.path.isdir(runtime):
        env["XDG_RUNTIME_DIR"] = runtime
    return env


async def run_cli(*args, timeout=15):
    cli = cli_path()
    if not os.access(cli, os.X_OK):
        return {"ok": False, "error": "the plugin's liquidframes-cli is missing; reinstall the plugin"}
    try:
        proc = await asyncio.create_subprocess_exec(
            cli, *args,
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
            env=user_env(),
        )
    except OSError as e:
        return {"ok": False, "error": str(e)}
    try:
        out, err = await asyncio.wait_for(proc.communicate(), timeout)
    except asyncio.TimeoutError:
        try:
            proc.kill()
        except ProcessLookupError:
            pass
        return {"ok": False, "error": "liquidframes-cli did not answer"}
    text = out.decode(errors="replace").strip()
    if text.startswith("{"):
        try:
            return json.loads(text)
        except ValueError:
            pass
    message = (err.decode(errors="replace") or text).strip()
    return {"ok": proc.returncode == 0, "error": "" if proc.returncode == 0 else message, "output": text}


def encode(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, float) and not value.is_integer():
        return repr(round(value, 3))
    return str(int(value))


class Plugin:
    async def status(self):
        return await run_cli("status", "--json")

    async def set_active(self, pid: int, active: bool):
        r = await run_cli("hook", "on" if active else "off", str(int(pid)))
        decky.logger.info("%s pid %d: %s", "hook" if active else "unhook", pid, r.get("error") or "ok")
        return r

    async def get_settings(self, process: str):
        return await run_cli("game", "get", process)

    async def set_setting(self, process: str, pid: int, key: str, value):
        if key not in SETTING_KEYS or not isinstance(value, (bool, int, float)):
            return {"ok": False, "error": "unknown setting %s" % key}
        r = await run_cli("game", "set", process, "%s=%s" % (key, encode(value)))
        if r.get("ok"):
            await self._reapply(pid)
        return r

    async def reset_settings(self, process: str, pid: int):
        r = await run_cli("game", "reset", process)
        if r.get("ok"):
            await self._reapply(pid)
        return r

    async def install_layer(self):
        r = await run_cli("layer", "install")
        decky.logger.info("layer install: %s", r.get("error") or "ok")
        return r

    async def _reapply(self, pid):
        s = await run_cli("status", "--json")
        for p in s.get("programs", []):
            if p.get("pid") == pid and p.get("active"):
                await run_cli("hook", "on", str(int(pid)))

    async def _main(self):
        decky.logger.info("LiquidFrames plugin loaded from %s", plugin_dir())

    async def _unload(self):
        pass

    async def _uninstall(self):
        pass
