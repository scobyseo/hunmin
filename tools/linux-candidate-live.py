#!/usr/bin/env python3
"""Run the FE24/FE25 candidate path on the real fcitx5 and IBus Linux stacks.

This is the on-demand #462 live measurement harness, not a ctest: it starts a
private Xvfb display and private D-Bus session, launches the stock fcitx5 or
ibus-daemon with the freshly built hunmin addon/engine, drives a real client
(`xim-harness` for fcitx5, `gtk-harness.py` for IBus) with XTEST, and reads the
resulting FE25 ring with tools/suggestion-record.py. It uses the committed
candidate artifact under libhunmin/data (never the synthetic fixture), enables
the flag-on writer with HUNMIN_SUGGESTION_ENABLED=1, and stores no typed or
candidate text in its reports.

The workload is a fixed synthetic sequence of layout prefixes and candidate
actions (accept rank 1/2, Escape dismiss, retype, space boundary). It is a real
stack latency/offer/accept measurement, not a natural-use typing session.

Usage:
  python3 tools/linux-candidate-live.py --build-dir build-462 --out <dir>
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import os
import platform
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
PKG_FRONT = ("fcitx5", "ibus")
LAYOUT = "sin3-p2-basic"

# Synthetic, layout-valid prefixes; each produces two shown candidates with the
# committed artifact on sin3-p2-basic. No words are recorded from these keys.
PREFIXES = ["kf", "kfa", "kfr", "kfs"]
# 28 offers: 8 accepted rank 0, 6 accepted rank 1, 6 Escape-dismissed, and
# 4 retyped offers (each also creates a second accepted offer).
ACTIONS = (
    [("accept", 0)] * 8
    + [("accept", 1)] * 6
    + [("dismiss", 0)] * 6
    + [("retype", 0)] * 4
)
REPEAT_ROUNDS = 2

PREREQ_TOOLS = ("Xvfb", "xwininfo", "xprop", "fcitx5", "fcitx5-remote", "ibus-daemon", "ibus", "gsettings")


def log(msg: str) -> None:
    print(msg, flush=True)


def run(cmd, *, env=None, check=True, capture=True, timeout=120, cwd=None):
    return subprocess.run(
        [str(c) for c in cmd],
        env=env,
        check=check,
        text=True,
        capture_output=capture,
        timeout=timeout,
        cwd=cwd,
    )


def find_gi_python() -> str | None:
    for p in (os.environ.get("HUNMIN_D3_PYTHON"), "/usr/bin/python3", "python3", sys.executable):
        if not p:
            continue
        if shutil.which(p) is None and not Path(p).is_file():
            continue
        r = run([p, "-c", "import gi"], check=False, timeout=10)
        if r.returncode == 0:
            return p
    return None


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def artifact_info() -> dict:
    cand = ROOT / "libhunmin" / "data" / "candidate"
    files = []
    for p in sorted(cand.glob("*")):
        if p.is_file():
            files.append({"name": p.name, "bytes": p.stat().st_size, "sha256": sha256_file(p)})
    return {
        "kind": "committed-derived-candidate-artifact",
        "root": "libhunmin/data/candidate",
        "files": files,
        "bytes": sum(f["bytes"] for f in files),
    }


def stop_group(proc: subprocess.Popen | None) -> None:
    if proc is None:
        return
    if proc.poll() is not None:
        return
    killpg = getattr(os, "killpg", None)
    try:
        if callable(killpg):
            killpg(proc.pid, signal.SIGTERM)
        else:
            proc.terminate()
    except Exception:
        try:
            proc.terminate()
        except Exception:
            pass
    try:
        proc.wait(timeout=3)
    except Exception:
        try:
            if callable(killpg):
                killpg(proc.pid, getattr(signal, "SIGKILL", signal.SIGTERM))
            else:
                proc.kill()
        except Exception:
            pass
        try:
            proc.wait(timeout=2)
        except Exception:
            pass


def stop_pid(pid: int | None) -> None:
    if not pid:
        return
    try:
        os.kill(pid, signal.SIGTERM)
    except Exception:
        return
    for _ in range(20):
        try:
            os.kill(pid, 0)
        except OSError:
            return
        time.sleep(0.05)
    try:
        os.kill(pid, getattr(signal, "SIGKILL", signal.SIGTERM))
    except Exception:
        pass


def make_display(stage: Path) -> tuple[str, Path, subprocess.Popen]:
    # A claim directory is atomic, like tests/e2e/run-d3.sh.
    for n in range(90, 110):
        claim = Path(f"/tmp/hunmin-d3-disp.{n}")
        try:
            claim.mkdir()
        except FileExistsError:
            try:
                old = int((claim / "pid").read_text().strip()) if (claim / "pid").is_file() else 0
            except ValueError:
                old = 0
            if old:
                try:
                    os.kill(old, 0)
                    continue
                except OSError:
                    pass
            try:
                shutil.rmtree(claim)
                claim.mkdir()
            except OSError:
                continue
        (claim / "pid").write_text(str(os.getpid()))
        disp = f":{n}"
        proc = subprocess.Popen(
            ["Xvfb", disp, "-screen", "0", "1280x1024x24", "-nolisten", "tcp"],
            stdout=open(stage / "xvfb.log", "w"),
            stderr=subprocess.STDOUT,
            start_new_session=True,
        )
        for _ in range(100):
            r = run(["xwininfo", "-root", "-display", disp], check=False, timeout=5)
            if r.returncode == 0:
                return disp, claim, proc
            if proc.poll() is not None:
                break
            time.sleep(0.05)
        stop_group(proc)
        shutil.rmtree(claim, ignore_errors=True)
        raise RuntimeError(f"Xvfb {disp} did not come up")
    raise RuntimeError("no free Xvfb display in :90..:109")


class PrivateSession:
    """Xvfb + private D-Bus, with an isolated XDG tree and no host-session env."""

    def __init__(self, stage: Path):
        self.stage = stage
        self.xvfb: subprocess.Popen | None = None
        self.bus_pid: int | None = None
        self.display = ""
        self.claim: Path | None = None
        self.env: dict[str, str] = {}

    def __enter__(self) -> "PrivateSession":
        self.display, self.claim, self.xvfb = make_display(self.stage)
        for p in ("home/.config", "home/.local/share", "cache", "runtime", "state",
                  "pkgdata/addon", "pkgdata/inputmethod", "ibus-component",
                  "data/fcitx5/conf", "config"):
            (self.stage / p).mkdir(parents=True, exist_ok=True)
        os.chmod(self.stage / "runtime", 0o700)

        # Shadow portal/kwallet services so fcitx5/classicui cannot activate
        # host daemons that would inherit our pipes.
        shadow = self.stage / "bus-shadow"
        svc_dir = shadow / "share" / "dbus-1" / "services"
        sys_dir = shadow / "share" / "dbus-1" / "system-services"
        svc_dir.mkdir(parents=True, exist_ok=True)
        sys_dir.mkdir(parents=True, exist_ok=True)
        for svc in (
            "org.freedesktop.portal.Desktop",
            "org.freedesktop.portal.Documents",
            "org.freedesktop.impl.portal.PermissionStore",
            "org.freedesktop.impl.portal.desktop.gtk",
            "org.freedesktop.impl.portal.desktop.kde",
            "org.freedesktop.impl.portal.desktop.kwallet",
            "org.kde.kwalletd5",
            "org.kde.kwalletd6",
        ):
            (svc_dir / f"{svc}.service").write_text(
                f"[D-BUS Service]\nName={svc}\nExec=/bin/true\n"
            )
        env = os.environ.copy()
        for key in (
            "WAYLAND_DISPLAY", "XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP",
            "XDG_SESSION_DESKTOP", "DESKTOP_SESSION", "GNOME_SHELL_SESSION_MODE",
            "MUTTER_SESSION_DBUS_DISPLAY", "IBUS_ADDRESS", "IBUS_COMPONENT_PATH",
            "IBUS_ENGINE", "FCITX_CONFIG_HOME", "FCITX_DATA_HOME",
            "FCITX_ADDON_DIRS", "FCITX_DATA_DIRS", "GTK_IM_MODULE",
            "XMODIFIERS", "GSETTINGS_BACKEND", "GSETTINGS_SCHEMA_DIR",
            "HUNMIN_IBUS_LAYOUT", "HUNMIN_SUGGESTION_ENABLED",
            "HUNMIN_SUGGESTION_INGEST", "HUNMIN_DATA_PATH",
        ):
            env.pop(key, None)
        env.update({
            "DISPLAY": self.display,
            "LANG": "C.UTF-8",
            "LC_ALL": "C.UTF-8",
            "HOME": str(self.stage / "home"),
            "XDG_CONFIG_HOME": str(self.stage / "home" / ".config"),
            "XDG_DATA_HOME": str(self.stage / "home" / ".local" / "share"),
            "XDG_CACHE_HOME": str(self.stage / "cache"),
            "XDG_RUNTIME_DIR": str(self.stage / "runtime"),
            "XDG_STATE_HOME": str(self.stage / "state"),
            "XDG_DATA_DIRS": f"{shadow / 'share'}:/usr/local/share:/usr/share",
            "HUNMIN_DATA_PATH": str(ROOT / "libhunmin" / "data"),
            "HUNMIN_SUGGESTION_ENABLED": "1",
            "HUNMIN_SUGGESTION_INGEST": "0",
        })
        r = run(
            ["dbus-daemon", "--session", "--fork", "--print-address=1", "--print-pid=1"],
            env=env, check=False, timeout=20,
        )
        if r.returncode != 0:
            raise RuntimeError("could not start private dbus-daemon")
        addr = r.stdout.splitlines()[0].strip()
        try:
            self.bus_pid = int(r.stdout.splitlines()[1].strip())
        except (IndexError, ValueError):
            self.bus_pid = None
        env["DBUS_SESSION_BUS_ADDRESS"] = addr
        self.env = env
        return self

    def __exit__(self, exc_type, exc, tb) -> None:
        if self.bus_pid:
            stop_pid(self.bus_pid)
        stop_group(self.xvfb)
        if self.claim:
            shutil.rmtree(self.claim, ignore_errors=True)


def inject(env: dict[str, str], keys: str, delay_ms: int = 30) -> None:
    xtest = ROOT / "tests" / "e2e" / "xtest-type.py"
    r = run([sys.executable, xtest, env["DISPLAY"], keys, str(delay_ms)], env=env, check=False, timeout=60)
    if r.returncode != 0:
        raise RuntimeError(f"key injection failed for {keys!r}: {r.stderr.strip()}")


def wait_for(predicate, timeout_s: float, interval_s: float = 0.05) -> bool:
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        try:
            if predicate():
                return True
        except Exception:
            pass
        time.sleep(interval_s)
    return False


def file_contains(path: Path, needle: str) -> bool:
    try:
        return needle in path.read_text(errors="replace")
    except OSError:
        return False


def drive_workload(env: dict[str, str], tag: str, stage: Path) -> dict:
    """Drive the fixed synthetic sequence; return no text, only counts."""
    actions = ACTIONS * REPEAT_ROUNDS
    injected = 0
    for i, (action, rank) in enumerate(actions):
        prefix = PREFIXES[i % len(PREFIXES)]
        inject(env, prefix)
        injected += len(prefix)
        time.sleep(0.10)
        if action == "accept":
            key = "1" if rank == 0 else "2"
            inject(env, key)
            injected += 1
            time.sleep(0.10)
        elif action == "dismiss":
            inject(env, "{Escape}")
            time.sleep(0.10)
        elif action == "retype":
            # The extra key changes the typed word: the old round is retyped
            # and the new shown list is accepted at rank 0.
            inject(env, "s")
            injected += 1
            time.sleep(0.10)
            inject(env, "1")
            injected += 1
            time.sleep(0.10)
        inject(env, " ")
        time.sleep(0.04)
    time.sleep(0.4)
    return {"rounds_planned": len(actions), "keys": injected, "stage": tag}


def start_fcitx5(build: Path, session: PrivateSession, stage: Path) -> tuple[subprocess.Popen, subprocess.Popen]:
    env = session.env.copy()
    addon_dir = build / "fcitx5-addon"
    conf_im = build / "frontends" / "fcitx5" / "test" / "inputmethod" / "hunmin.conf"
    conf_addon = build / "frontends" / "fcitx5" / "test" / "addon" / "hunmin.conf"
    if not (addon_dir / "libhunmin.so").is_file():
        raise RuntimeError(f"missing {addon_dir / 'libhunmin.so'}")
    if not conf_im.is_file() or not conf_addon.is_file():
        raise RuntimeError("fcitx5 staged hunmin.conf files missing from build dir")
    shutil.copy2(conf_im, stage / "pkgdata" / "inputmethod" / "hunmin.conf")
    shutil.copy2(conf_addon, stage / "pkgdata" / "addon" / "hunmin.conf")
    shutil.copy2(addon_dir / "libhunmin.so", stage / "pkgdata" / "addon" / "libhunmin.so")

    (stage / "config" / "profile").write_text(
        f"""[Groups/0]
Name=Default
Default Layout=us
DefaultIM=hunmin

[Groups/0/Items/0]
Name=keyboard-us
Layout=

[Groups/0/Items/1]
Name=hunmin
Layout={LAYOUT}

[GroupOrder]
0=Default
"""
    )
    (stage / "config" / "config").write_text(
        """[Behavior]
ActiveByDefault=True
ResetStateWhenFocusIn=All
DisabledAddons=kimpanel
DisabledAddons=virtualkeyboard
DisabledAddons=notificationitem
DisabledAddons=notifications
"""
    )
    env.update({
        "FCITX_CONFIG_HOME": str(stage / "config"),
        "FCITX_DATA_HOME": str(stage / "data"),
        "FCITX_ADDON_DIRS": f"{stage / 'pkgdata' / 'addon'}:/usr/lib/x86_64-linux-gnu/fcitx5",
        "FCITX_DATA_DIRS": f"{stage / 'pkgdata'}:/usr/share/fcitx5",
        "XMODIFIERS": "@im=fcitx",
        "LD_LIBRARY_PATH": f"{build}:{env.get('LD_LIBRARY_PATH', '')}",
    })
    daemon_log = stage / "fcitx5.log"
    daemon = subprocess.Popen(
        ["fcitx5"], env=env, cwd=stage / "home",
        stdout=open(daemon_log, "w"), stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    up = wait_for(
        lambda: (
            daemon.poll() is None
            and "@server=fcitx" in run(
                ["xprop", "-root", "-display", session.display], env=env, check=False, timeout=5
            ).stdout
            and file_contains(daemon_log, "Loaded addon hunmin")
        ),
        20.0,
    )
    if not up:
        raise RuntimeError(f"fcitx5 did not come up; see {daemon_log}")
    run(["fcitx5-remote", "-o"], env=env, check=False, timeout=10)
    time.sleep(0.3)

    harness_out = stage / "client.log"
    harness = subprocess.Popen(
        [str(build / "xim-harness")], env=env, cwd=stage / "home",
        stdin=subprocess.DEVNULL, stdout=open(harness_out, "w"), stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    if not wait_for(lambda: harness.poll() is None and file_contains(harness_out, "READY"), 10.0):
        raise RuntimeError(f"fcitx5 XIM harness never became ready; see {harness_out}")
    time.sleep(0.5)
    return daemon, harness


def start_ibus(build: Path, session: PrivateSession, stage: Path, gi_python: str) -> tuple[subprocess.Popen, subprocess.Popen]:
    env = session.env.copy()
    engine = build / "frontends" / "ibus" / "hunmin-ibus"
    component = build / "frontends" / "ibus" / "hunmin.xml"
    memconf = shutil.which("ibus-memconf") or "/usr/libexec/ibus-memconf"
    if not engine.is_file() or not component.is_file():
        raise RuntimeError("IBus engine/component missing from build dir")
    if not Path(memconf).is_file():
        raise RuntimeError(f"ibus-memconf not found at {memconf}")
    xml = component.read_text()
    # Rewrite <exec>...</exec> to the built engine binary.
    xml = re.sub(r"<exec>.*?</exec>", f"<exec>{engine} --ibus</exec>", xml, flags=re.S)
    (stage / "ibus-component" / "hunmin.xml").write_text(xml)
    schema_dir = build / "frontends" / "ibus" / "glib-2.0" / "schemas"
    if not (schema_dir / "gschemas.compiled").is_file():
        raise RuntimeError(f"missing compiled IBus schema in {schema_dir}")
    env.update({
        "IBUS_COMPONENT_PATH": str(stage / "ibus-component"),
        "GSETTINGS_BACKEND": "memory",
        "GSETTINGS_SCHEMA_DIR": str(schema_dir),
        "HUNMIN_IBUS_LAYOUT": LAYOUT,
        "XMODIFIERS": "@im=ibus",
        "LD_LIBRARY_PATH": f"{build}:{env.get('LD_LIBRARY_PATH', '')}",
    })
    daemon_log = stage / "ibus-daemon.log"
    daemon = subprocess.Popen(
        ["ibus-daemon", "-x", "-c", memconf, "-p", "disable"],
        env=env, cwd=stage / "home",
        stdout=open(daemon_log, "w"), stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    def listed() -> bool:
        r = run(["ibus", "list-engine"], env=env, check=False, timeout=10)
        return "Hunmin" in r.stdout
    if not wait_for(listed, 20.0):
        raise RuntimeError(f"ibus-daemon did not register Hunmin; see {daemon_log}")
    r = run(["ibus", "engine", "hunmin"], env=env, check=False, timeout=20)
    if r.returncode != 0:
        raise RuntimeError(f"ibus engine hunmin failed: {r.stdout}{r.stderr}")
    time.sleep(0.5)

    harness_out = stage / "client.log"
    harness_env = env.copy()
    harness_env.update({"GTK_IM_MODULE": "ibus", "GDK_BACKEND": "x11"})
    harness = subprocess.Popen(
        [gi_python, str(ROOT / "tests" / "e2e" / "gtk-harness.py")],
        env=harness_env, cwd=stage / "home",
        stdin=subprocess.DEVNULL, stdout=open(harness_out, "w"), stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    if not wait_for(
        lambda: harness.poll() is None
        and file_contains(harness_out, "READY")
        and file_contains(harness_out, "IMCTX:ibus"),
        15.0,
    ):
        raise RuntimeError(f"IBus GTK harness never became ready; see {harness_out}")
    # IBus starts the engine lazily; wait for the child before keys arrive.
    def engine_spawned() -> bool:
        r = run(["ps", "-o", "args=", "--ppid", str(daemon.pid)], check=False, timeout=5)
        return str(engine) in r.stdout
    wait_for(engine_spawned, 10.0)
    time.sleep(0.6)
    return daemon, harness


def read_ring_frontend(
    frontend: str, ring: Path, out_dir: Path, run_meta: dict
) -> dict:
    fm_out = out_dir / frontend
    fm_out.mkdir(parents=True, exist_ok=True)
    meta_path = fm_out / "run-meta.json"
    meta_path.write_text(json.dumps(run_meta, indent=2) + "\n")
    env = os.environ.copy()
    env["PYTHONUTF8"] = "1"
    r = run(
        [
            sys.executable, str(ROOT / "tools" / "suggestion-record.py"),
            "--ring", str(ring), "--run-meta", str(meta_path),
            "--out", str(fm_out), "--json",
        ],
        env=env, check=False, timeout=120,
    )
    if r.returncode != 0:
        raise RuntimeError(f"suggestion-record.py failed for {frontend}: {r.stderr.strip()}")
    return json.loads(r.stdout)


def summary_of(report: dict) -> dict:
    """Only counts/latency (never candidate text) for the caller summary."""
    return {
        "records_valid": report.get("records", {}).get("valid"),
        "rounds": report.get("rounds"),
        "candidates": report.get("candidates"),
        "accepted_share": report.get("accepted_share"),
        "accepted_precision": report.get("accepted_precision"),
        "latency_us": report.get("latency_us"),
        "by_version": report.get("by_version"),
        "by_surface": report.get("by_surface"),
        "by_layout": report.get("by_layout"),
        "coverage": report.get("coverage"),
        "ingest_binding": report.get("ingest_binding"),
    }


def measure_frontend(
    frontend: str, build: Path, out_dir: Path, gi_python: str, keep_stage: bool = False
) -> dict:
    stage = Path(tempfile.mkdtemp(prefix=f"hunmin-462-{frontend}-", dir="/tmp"))
    daemon = None
    harness = None
    try:
        with PrivateSession(stage) as session:
            if frontend == "fcitx5":
                daemon, harness = start_fcitx5(build, session, stage)
            else:
                daemon, harness = start_ibus(build, session, stage, gi_python)
            workload = drive_workload(session.env, frontend, stage)
            time.sleep(0.3)
            stop_group(harness)
            harness = None
            stop_group(daemon)
            daemon = None
            ring = stage / "state" / "hunmin" / "suggestion-ring"
            if not ring.is_file():
                raise RuntimeError(f"{frontend}: no FE25 ring created at {ring}")
            run_meta = {
                "run_label": "linux-candidate-live",
                "setup": "live-stack-synthetic",
                "build": "build-462",
                "layout": LAYOUT,
                "surface": "physical",
                "frontend": frontend,
                "session_count": 1,
                "options": {
                    "candidate_shown_max": 2,
                    "candidate_show_exact": 0,
                    "candidate_min_margin_milli": 0,
                    "candidate_select_key": "tap",
                    "candidate_digit_select": 1,
                    "option_source": "default",
                },
                "switch": "off",
                "ingest_binding": "unbound",
                "arm": "on",
                "provider": "absent",
            }
            report = read_ring_frontend(frontend, ring, out_dir, run_meta)
            return {"workload": workload, "summary": summary_of(report),
                    "report": f"{frontend}/report.json", "meta": f"{frontend}/meta.json"}
    finally:
        stop_group(harness)
        stop_group(daemon)
        if keep_stage:
            log(f"kept stage: {stage}")
        else:
            # The ring is already read; remove scratch.
            shutil.rmtree(stage, ignore_errors=True)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--build-dir", required=True, help="HUNMIN_SUGGESTION_RECORD=ON build dir")
    ap.add_argument("--out", required=True, help="output directory for per-frontend reports and meta.json")
    ap.add_argument("--frontend", choices=("fcitx5", "ibus", "both"), default="both")
    ap.add_argument("--keep-stage", action="store_true", help="keep private Xvfb/stage logs for diagnosis")
    args = ap.parse_args()

    build = Path(args.build_dir).resolve()
    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)
    missing = [t for t in PREREQ_TOOLS if shutil.which(t) is None]
    if missing:
        print(f"skip: missing tools: {' '.join(missing)}", file=sys.stderr)
        return 77
    gi_python = find_gi_python()
    if gi_python is None:
        print("skip: no python3 with gobject-introspection (gi) for the GTK harness", file=sys.stderr)
        return 77
    if not (build / "libhunmin.so").is_file():
        print(f"skip: {build} has no libhunmin.so; configure with HUNMIN_SUGGESTION_RECORD=ON", file=sys.stderr)
        return 77
    if not file_contains(build / "CMakeCache.txt", "HUNMIN_SUGGESTION_RECORD:BOOL=ON"):
        print("skip: build dir was not configured with -DHUNMIN_SUGGESTION_RECORD=ON", file=sys.stderr)
        return 77

    frontends = list(PKG_FRONT) if args.frontend == "both" else [args.frontend]
    results = {}
    for fe in frontends:
        log(f"== {fe}: launching private Xvfb + D-Bus + real daemon ==")
        results[fe] = measure_frontend(fe, build, out_dir, gi_python, args.keep_stage)
        s = results[fe]["summary"]
        log(f"{fe}: records={s['records_valid']} rounds_shown={(s['rounds'] or {}).get('shown')} "
            f"selected={(s['rounds'] or {}).get('selected')} kept={(s['rounds'] or {}).get('kept')} "
            f"dismissed={(s['rounds'] or {}).get('dismissed')} retyped={(s['rounds'] or {}).get('retyped')} "
            f"lat_p50_us={(s['latency_us'] or {}).get('p50')} lat_p90_us={(s['latency_us'] or {}).get('p90')}")

    git_sha = run(["git", "-C", str(ROOT), "rev-parse", "HEAD"], check=False).stdout.strip()
    git_dirty = bool(run(
        ["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"],
        check=False,
    ).stdout.strip())
    cpu = ""
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.lower().startswith("model name"):
                cpu = line.split(":", 1)[1].strip()
                break
    except OSError:
        pass
    meta = {
        "schema": 1,
        "producedBy": "tools/linux-candidate-live.py",
        "producedAtUtc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
        "host": {
            "hostname": platform.node(),
            "uname": platform.platform(),
            "cpu": cpu,
            "python": sys.version.split()[0],
        },
        "source": {"gitSha": git_sha, "dirty": git_dirty},
        "build": {
            "configuration": "HUNMIN_SUGGESTION_RECORD=ON",
            "layout": LAYOUT,
            "artifact": artifact_info(),
        },
        "workload": {
            "kind": "synthetic-fixed-prefix-and-candidate-actions",
            "naturalUse": False,
            "frontends": results,
        },
        "exclusions": [
            "No typed or candidate text is recorded; reports are produced by tools/suggestion-record.py.",
            "This is a synthetic live-stack measurement, not a maintainer natural-use session or prompt sheet.",
            "fcitx5 runs with classicui enabled; IBus runs with its panel disabled (-p disable).",
            "The FE25 refresh latency window excludes UI rendering, writer I/O and injection delay.",
        ],
    }
    (out_dir / "meta.json").write_text(json.dumps(meta, indent=2) + "\n")
    log(f"wrote {out_dir / 'meta.json'} and per-frontend report.json/meta.json")
    return 0


if __name__ == "__main__":
    sys.exit(main())
