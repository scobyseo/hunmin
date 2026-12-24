#!/usr/bin/env python3
"""Measure the on-screen candidate model on a named emulator/device (#456).

The harness runs CandidateDeviceMeasurementTest on a fresh app process and
writes count/timing/memory results only -- never typed or candidate text. The
output directory is supplied with --out and receives result.json plus meta.json
(provenance and device facts). Emulator numbers are named as emulator numbers;
a physical-phone measurement needs --serial <serial> and is recorded separately.

Usage:
  source ~/work/.env.toolchain
  python3 tools/android-candidate-measure.py --out /path/to/artefact
"""
from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import math
import os
import signal
import subprocess
import sys
import time
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
APP_DIR = ROOT / "frontends" / "android"
PKG = "org.hunmin.ime"
TEST_CLASS = "org.hunmin.ime.CandidateDeviceMeasurementTest"
RUNNER = f"{PKG}.test/androidx.test.runner.AndroidJUnitRunner"
RESULT_REMOTE = "files/candidate-measurement.json"


def fail(msg: str) -> None:
    print(f"FAIL: {msg}", file=sys.stderr)
    sys.exit(1)


def run(cmd, *, env=None, check=True, capture=False, timeout=None, cwd=None):
    return subprocess.run(
        [str(c) for c in cmd],
        env=env,
        check=check,
        text=True,
        capture_output=capture,
        timeout=timeout,
        cwd=cwd,
    )


def adb_cmd(adb: Path, serial: str, *args):
    return [str(adb), "-s", serial, *map(str, args)]


def adb_shell(adb: Path, serial: str, shell: str, *, check=True, timeout=60):
    return run(adb_cmd(adb, serial, "shell", shell), check=check, capture=True, timeout=timeout)


def prop(adb: Path, serial: str, name: str) -> str:
    r = run(adb_cmd(adb, serial, "shell", "getprop", name), check=False, capture=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def adb_devices(adb: Path) -> list[tuple[str, str]]:
    r = run([str(adb), "devices"], check=True, capture=True)
    out = []
    for line in r.stdout.splitlines()[1:]:
        parts = line.split()
        if len(parts) >= 2:
            out.append((parts[0], parts[1]))
    return out


def start_emulator(emu: Path, adb: Path, avd: str, out_dir: Path) -> tuple[str, int | None]:
    if not emu.is_file():
        fail(f"no emulator binary at {emu}")
    r = run([str(emu), "-list-avds"], check=False, capture=True)
    if r.returncode != 0 or avd not in [x.strip() for x in r.stdout.splitlines() if x.strip()]:
        fail(f"no AVD named {avd!r}; available: {r.stdout.strip() or '(none)'}")
    log = open(out_dir / "emulator.log", "w")
    proc = subprocess.Popen(
        [
            str(emu), "-avd", avd, "-no-window", "-no-audio", "-no-boot-anim",
            "-gpu", "swiftshader_indirect", "-no-snapshot",
        ],
        stdout=log,
        stderr=subprocess.STDOUT,
        start_new_session=True,
    )
    try:
        run([str(adb), "wait-for-device"], timeout=180, capture=True)
        deadline = time.time() + 180
        booted = False
        while time.time() < deadline:
            r = run([str(adb), "shell", "getprop", "sys.boot_completed"], check=False, capture=True)
            if r.stdout.strip() == "1":
                booted = True
                break
            time.sleep(2)
        if not booted:
            fail("the emulator did not finish booting in 180 s")
        serials = [s for s, st in adb_devices(adb) if st == "device" and s.startswith("emulator-")]
        if not serials:
            fail("the booted emulator has no adb serial")
        return serials[0], proc.pid
    except Exception:
        stop_pid(proc.pid)
        raise


def stop_pid(pid: int | None) -> None:
    if not pid:
        return
    killpg = getattr(os, "killpg", None)
    if callable(killpg):
        try:
            killpg(pid, signal.SIGTERM)
            return
        except Exception:
            pass
    try:
        os.kill(pid, signal.SIGTERM)
    except Exception:
        pass


def run_instrument(adb: Path, serial: str, method: str, out_dir: Path, log_name: str) -> str:
    cmd = adb_cmd(
        adb, serial, "shell", "am", "instrument", "-w", "-r",
        "-e", "class", f"{TEST_CLASS}#{method}", RUNNER,
    )
    r = run(cmd, check=False, capture=True, timeout=300)
    text = (r.stdout or "") + (r.stderr or "")
    (out_dir / log_name).write_text(text)
    if r.returncode != 0 or "INSTRUMENTATION_CODE: -1" not in text:
        fail(f"instrumentation {method} failed; see {out_dir / log_name}\n{text[-2000:]}")
    return text


def build_apks(out_dir: Path) -> None:
    gradlew = APP_DIR / "gradlew"
    if not gradlew.is_file():
        fail(f"no gradlew at {gradlew}")
    env = os.environ.copy()
    java_home = Path(env.get("JAVA_HOME") or Path.home() / "toolchains" / "jdk-17.0.20.1+1")
    env["JAVA_HOME"] = str(java_home)
    env["PATH"] = f"{java_home / 'bin'}:{env.get('PATH', '')}"
    env.setdefault("ANDROID_HOME", str(Path.home() / "Android" / "Sdk"))
    env.setdefault("ANDROID_NDK", str(Path(env["ANDROID_HOME"]) / "ndk" / "27.3.13750724"))
    r = run(
        [str(gradlew), "--quiet", ":app:assembleDebug", ":app:assembleDebugAndroidTest"],
        env=env, check=False, capture=True, cwd=APP_DIR,
    )
    (out_dir / "gradle.log").write_text((r.stdout or "") + (r.stderr or ""))
    if r.returncode != 0:
        fail(f"Gradle build failed; see {out_dir / 'gradle.log'}")


def find_one(pattern: str) -> Path:
    matches = sorted(ROOT.glob(pattern), key=lambda p: p.stat().st_mtime)
    if not matches:
        fail(f"no APK matching {pattern}")
    return matches[-1]


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def quantile_nearest_rank(values: list[int], pct: float) -> int:
    if not values:
        return 0
    s = sorted(values)
    idx = max(0, math.ceil(pct / 100.0 * len(s)) - 1)
    idx = min(idx, len(s) - 1)
    return s[idx]


def summarize(values: list[int]) -> dict:
    return {
        "n": len(values),
        "minUs": min(values) if values else 0,
        "p50Us": quantile_nearest_rank(values, 50),
        "p90Us": quantile_nearest_rank(values, 90),
        "p95Us": quantile_nearest_rank(values, 95),
        "p99Us": quantile_nearest_rank(values, 99),
        "maxUs": max(values) if values else 0,
    }


def apk_candidate_assets(apk: Path) -> dict:
    files = []
    total_c = 0
    total_u = 0
    with zipfile.ZipFile(apk) as z:
        for info in z.infolist():
            if info.filename.startswith("assets/data/candidate/"):
                files.append({
                    "name": info.filename,
                    "compressedBytes": info.compress_size,
                    "uncompressedBytes": info.file_size,
                    "crc32": f"{info.CRC:08x}",
                })
                total_c += info.compress_size
                total_u += info.file_size
    return {
        "entries": files,
        "fileCount": len(files),
        "compressedBytes": total_c,
        "uncompressedBytes": total_u,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out", required=True, help="directory for result.json and meta.json")
    ap.add_argument("--avd", default="hunmin-e2e", help="AVD name (default hunmin-e2e)")
    ap.add_argument("--serial", help="use this adb serial instead of booting/selecting an emulator")
    ap.add_argument("--skip-build", action="store_true", help="reuse existing debug/test APKs")
    ap.add_argument("--keep-emulator", action="store_true", help="leave an emulator started by this script running")
    args = ap.parse_args()

    out_dir = Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    android_home = Path(os.environ.get("ANDROID_HOME") or Path.home() / "Android" / "Sdk")
    adb = android_home / "platform-tools" / "adb"
    emu = android_home / "emulator" / "emulator"
    if not adb.is_file():
        fail(f"no adb at {adb}")

    serial = args.serial
    emulator_pid = None
    emulator_started = False
    try:
        if serial:
            serial = serial.strip()
            if not any(s == serial and st == "device" for s, st in adb_devices(adb)):
                fail(f"device serial {serial!r} is not attached")
        else:
            emulators = [s for s, st in adb_devices(adb) if st == "device" and s.startswith("emulator-")]
            if emulators:
                serial = emulators[0]
            else:
                serial, emulator_pid = start_emulator(emu, adb, args.avd, out_dir)
                emulator_started = True

        is_emulator = serial.startswith("emulator-")
        avd_name = ""
        if is_emulator:
            r = run(adb_cmd(adb, serial, "emu", "avd", "name"), check=False, capture=True)
            avd_name = r.stdout.replace("OK", "").strip()

        if not args.skip_build:
            build_apks(out_dir)

        app_apk = find_one("frontends/android/app/build/outputs/apk/debug/hunmin-*.apk")
        test_apk = find_one("frontends/android/app/build/outputs/apk/androidTest/debug/*androidTest*.apk")

        for apk in (app_apk, test_apk):
            r = run(adb_cmd(adb, serial, "install", "-r", "-g", apk), check=False, capture=True, timeout=180)
            if r.returncode != 0:
                fail(f"adb install failed for {apk}: {r.stdout}{r.stderr}")

        # A fresh process for preparation and another for measurement, so the
        # cold prepare has no previously loaded candidate data or service state.
        run(adb_cmd(adb, serial, "shell", "am", "force-stop", PKG), check=False, capture=True)
        run_instrument(adb, serial, "prepareData", out_dir, "instrument-prepare.log")

        run(adb_cmd(adb, serial, "shell", "am", "force-stop", PKG), check=False, capture=True)
        adb_shell(adb, serial, f"run-as {PKG} rm -f {RESULT_REMOTE}", check=False)
        run_instrument(adb, serial, "measureCandidateModel", out_dir, "instrument-measure.log")

        r = run(
            adb_cmd(adb, serial, "exec-out", "run-as", PKG, "cat", RESULT_REMOTE),
            check=False, capture=True, timeout=60,
        )
        if r.returncode != 0 or not r.stdout.strip():
            fail(f"could not read {RESULT_REMOTE} through run-as: {r.stderr}")
        result = json.loads(r.stdout)

        warm_refresh = summarize(result["workload"]["refreshSamplesUs"])
        warm_key = summarize(result["workload"]["keyPathSamplesUs"])
        summary = {
            "warmRefresh": warm_refresh,
            "warmKeyPath": warm_key,
            "coldFirstKeyUs": result["coldFirstKey"]["refreshUs"],
            "coldFirstKeyPathUs": result["coldFirstKey"]["keyPathUs"],
            "prepareUs": result["prepare"]["elapsedUs"],
            "rssDeltaBytes": result["prepare"]["rssDeltaBytes"],
            "peakDuringLoadBytes": result["prepare"]["peakDuringLoadBytes"],
            "artifactBytes": result["artifactBytes"],
        }
        result["summary"] = summary

        apk_candidate = apk_candidate_assets(app_apk)
        host_result = {
            "schema": 1,
            "tool": "tools/android-candidate-measure.py",
            "device": {
                "serial": serial,
                "kind": "emulator" if is_emulator else "physical",
                "avd": avd_name,
                "avdRequested": args.avd if is_emulator else "",
                "emulatorStartedByTool": emulator_started,
                "manufacturer": prop(adb, serial, "ro.product.manufacturer"),
                "model": prop(adb, serial, "ro.product.model"),
                "device": prop(adb, serial, "ro.product.device"),
                "androidRelease": prop(adb, serial, "ro.build.version.release"),
                "sdk": prop(adb, serial, "ro.build.version.sdk"),
                "abi": prop(adb, serial, "ro.product.cpu.abi"),
                "hardware": prop(adb, serial, "ro.hardware"),
                "wmSize": adb_shell(adb, serial, "wm size", check=False).stdout.strip(),
                "wmDensity": adb_shell(adb, serial, "wm density", check=False).stdout.strip(),
            },
            "apk": {
                "path": str(app_apk.relative_to(ROOT)),
                "bytes": app_apk.stat().st_size,
                "sha256": sha256_file(app_apk),
                "candidateAssets": apk_candidate,
            },
            "result": result,
        }
        (out_dir / "result.json").write_text(json.dumps(host_result, indent=2) + "\n")

        candidate_files = []
        for p in sorted((ROOT / "libhunmin" / "data" / "candidate").glob("*")):
            if p.is_file():
                candidate_files.append({
                    "name": p.name,
                    "bytes": p.stat().st_size,
                    "sha256": sha256_file(p),
                })

        git_sha = run(["git", "-C", str(ROOT), "rev-parse", "HEAD"], check=False, capture=True).stdout.strip()
        git_dirty = run(
            ["git", "-C", str(ROOT), "status", "--porcelain", "--untracked-files=no"],
            check=False, capture=True,
        ).stdout.strip() != ""
        meta = {
            "schema": 1,
            "producedBy": "tools/android-candidate-measure.py",
            "producedAtUtc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "source": {"gitSha": git_sha, "dirty": git_dirty},
            "device": host_result["device"],
            "method": {
                "test": f"{TEST_CLASS}#measureCandidateModel",
                "surface": result["surface"],
                "layout": result["layout"],
                "workload": "deterministic pseudo-random dubeolsik key sequence; synthetic latency benchmark, not natural-use text",
                "quantile": "nearest-rank",
                "refreshWindow": "candidate_refresh() through every JNI accessor read used by the service snapshot",
                "noTypedTextRecorded": True,
                "phoneMeasurementSubstitute": False,
            },
            "artifact": {
                "files": candidate_files,
                "bytes": sum(f["bytes"] for f in candidate_files),
            },
            "exclusions": [
                "No typed or candidate text is stored in result.json.",
                "No natural-use typing session, prompt sheet or personal log was used.",
                "Emulator numbers are named emulator numbers and are not substituted for phone numbers.",
                "UI rendering, prepare/load, and FE25 writer I/O are outside the refresh latency window.",
            ],
        }
        (out_dir / "meta.json").write_text(json.dumps(meta, indent=2) + "\n")

        print(f"wrote {out_dir / 'result.json'}")
        print(f"wrote {out_dir / 'meta.json'}")
        print(f"device: {context(host_result['device'])}")
        print(f"artifact: {result['artifactFiles']} files, {result['artifactBytes']} bytes; "
              f"APK candidate assets: {apk_candidate['fileCount']} entries, "
              f"{apk_candidate['compressedBytes']} compressed bytes")
        print(f"prepare: {result['prepare']['elapsedUs']} us; "
              f"RSS delta {result['prepare']['rssDeltaBytes']} bytes; "
              f"peak during load {result['prepare']['peakDuringLoadBytes']} bytes")
        print(f"cold first key: refresh {result['coldFirstKey']['refreshUs']} us; "
              f"key path {result['coldFirstKey']['keyPathUs']} us")
        print(f"warm refresh ({warm_refresh['n']} keys): p50 {warm_refresh['p50Us']} us, "
              f"p90 {warm_refresh['p90Us']} us, p95 {warm_refresh['p95Us']} us, "
              f"max {warm_refresh['maxUs']} us")
        print(f"warm key path: p50 {warm_key['p50Us']} us, p95 {warm_key['p95Us']} us, "
              f"max {warm_key['maxUs']} us")
        print(f"rounds: {result['workload']['roundsWithCandidates']}/{result['workload']['keys']} with candidates, "
              f"{result['workload']['shownRounds']} shown, "
              f"{result['workload']['completionRounds']} completion, "
              f"{result['workload']['correctionRounds']} correction")
        return 0
    finally:
        if emulator_started and emulator_pid and not args.keep_emulator:
            stop_pid(emulator_pid)


def context(dev: dict) -> str:
    kind = dev.get("kind", "device")
    if kind == "emulator":
        return f"emulator {dev.get('avd') or dev.get('serial')} (serial {dev.get('serial')})"
    return f"{dev.get('manufacturer')} {dev.get('model')} (serial {dev.get('serial')})"


if __name__ == "__main__":
    sys.exit(main())
