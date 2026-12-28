"""Opt-in offline regression runner. Not invoked by build or packaging."""
import argparse
from datetime import datetime
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

from build_windows import BUILD, QT, RELEASE, ROOT, run, toolchain


def compile_fixture():
    errors = []
    _, cmake, _ = toolchain(errors)
    if errors:
        raise SystemExit("\n".join(errors))
    directory = BUILD / "offline"
    run("offline-configure", [cmake, "-S", ROOT / "tests/offline", "-B", directory,
                              "-G", "Visual Studio 17 2022", "-A", "x64",
                              f"-DCMAKE_PREFIX_PATH={QT}"])
    run("offline-build", [cmake, "--build", directory, "--config", "Release",
                          "--target", "AIShotOffline"])
    return directory / "Release/AIShotOffline.exe"


def collect(name, command, report, env, expected):
    # An early single-instance exit can return 0. Only trust a fresh report.
    if report.exists():
        raise SystemExit(f"Report already exists: {report}")
    try:
        result = subprocess.run(command, env=env, cwd=report.parent, timeout=90,
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        code = result.returncode
    except subprocess.TimeoutExpired:
        code = 124
    except OSError as exc:
        print(f"{name}: {exc}")
        code = 126
    text = report.read_text("utf-8-sig", errors="replace") if report.exists() else ""
    passed = len(re.findall(r"^(?:OK\b|PASS\s*:)", text, re.MULTILINE))
    failed = len(re.findall(r"^FAIL", text, re.MULTILINE))
    skipped = 0
    if name == "translate" and "engine checks skipped" in text:
        # Only the 12 model-dependent cases may be absent.
        skipped = 12
        expected -= skipped
    ok = code == 0 and failed == 0 and passed >= expected
    print(f"{name}: exit={code} pass={passed} fail={failed} skipped={skipped} report={report.name}")
    return dict(group=name, exit=code, passed=passed, failed=failed, ok=ok,
                report=report.name if text else None, minimum=expected, skipped=skipped)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compile-only", action="store_true", help="Build the fixture and stop")
    parser.add_argument("--with-translation", action="store_true",
                        help="Include the existing translation self-check, which uses local loopback")
    args = parser.parse_args()
    fixture = compile_fixture()
    if args.compile_only:
        return 0
    if not (RELEASE / "AIShot.exe").is_file():
        raise SystemExit("Build the Release first with build-windows.bat")
    out = BUILD / "reports" / datetime.now().strftime("%Y%m%d-%H%M%S-%f")
    out.mkdir(parents=True)
    print(out)
    env = {k: v for k, v in os.environ.items() if not k.startswith("AISHOT_")}
    env.update(TMP=str(out), TEMP=str(out), AISHOT_MODELS_DIR=str(RELEASE / "models"),
               PATH=str(QT / "bin") + os.pathsep + env["PATH"],
               QT_PLUGIN_PATH=str(QT / "plugins"), QT_QPA_PLATFORM="offscreen")
    results = [collect("delivery", [fixture, "-o", "delivery.txt,txt"],
                       out / "delivery.txt", env, 7)]
    # No real profile, browser, model downloads or auto-update path. The
    # optional translation group only uses the existing local mock service.
    groups = [("scroll-ui", 16), ("scroll", 32), ("ocr", 16)]
    if args.with_translation:
        groups.append(("translate", 60))
    with tempfile.TemporaryDirectory(dir=out, prefix="isolated-") as directory:
        sandbox = Path(directory)
        app = sandbox / "AIShot.exe"
        shutil.copy2(RELEASE / "AIShot.exe", app)
        for dll in ("onnxruntime.dll", "ctranslate2.dll", "libiomp5md.dll"):
            shutil.copy2(RELEASE / dll, sandbox)
        (sandbox / "portable.flag").touch()
        (sandbox / "aishot.ini").write_text(
            "[General]\npreloadAiWeb=false\nropeEnabled=false\n"
            "[Shortcuts]\nTAKE_SCREENSHOT=\nOPEN_AI_CHAT=\n", encoding="utf-8")
        for name, minimum in groups:
            report = out / f"aishot-{name}-test.txt"
            results.append(collect(name, [app, f"--{name}-test"], report, env, minimum))
    summary = {"results": results, "passed": sum(r["passed"] for r in results),
               "skipped": sum(r["skipped"] for r in results),
               "excluded": [] if args.with_translation else ["translate"],
               "ok": all(r["ok"] for r in results)}
    (out / "summary.json").write_text(json.dumps(summary, indent=2), "utf-8")
    if any(r["report"] is None and r["exit"] == 0 for r in results):
        print("Missing report despite exit 0. An existing AIShot instance may be active.")
    return 0 if summary["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
