#!/usr/bin/env python3
"""Stage the downloadable local-translation components and manifest.json.

Layout produced under --out (upload the whole folder to ModelScope):

    manifest.json
    README.md          (copied from packaging/model-packages/README.md)
    packages/
        mt-runtime/ctranslate2.dll.qz
        mt-runtime/libiomp5md.dll.qz
        zh-en/{model.bin,config.json,source.spm,target.spm,shared_vocabulary.json}.qz
        en-zh/...
        zh-ja/...
        ja-zh/...

manifest.json lists every file with its relative install path (under the
models root), download byte size and SHA-256. Files are stored as ".qz"
(qCompress-compatible: 4-byte big-endian length + zlib stream) so the
download is smaller than the raw model; `installedSize` / `installedSha256`
describe the unpacked file. AIShot's ComponentStore reads manifest.json from
<baseUrl>/manifest.json, fetches <baseUrl>/<file url>, verifies SHA-256,
unpacks and verifies the unpacked size/hash before moving the file into
place.

Usage:
    python packaging/model-packages/build.py
    python packaging/model-packages/build.py --out build/model-packages
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import struct
import sys
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

DIRECTIONS = [
    ("zh-en", "中文 → 英文", "OPUS-MT 中→英 INT8 模型，离线翻译使用"),
    ("en-zh", "英文 → 中文", "OPUS-MT 英→中 INT8 模型，离线翻译使用"),
    ("zh-ja", "中文 → 日文", "OPUS-MT 中→日 INT8 模型，离线翻译使用"),
    ("ja-zh", "日文 → 中文", "OPUS-MT 日→中 INT8 模型，离线翻译使用"),
]

MODEL_FILES = [
    "model.bin",
    "config.json",
    "source.spm",
    "target.spm",
    "shared_vocabulary.json",
]

RUNTIME_ID = "mt-runtime"


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def default_models_dir() -> Path:
    local = os.environ.get("LOCALAPPDATA")
    if local:
        return Path(local) / "AIShot" / "AIShot" / "models"
    return Path.home() / "AppData" / "Local" / "AIShot" / "AIShot" / "models"


def default_runtime_dir() -> Path:
    env = os.environ.get("AISHOT_DEPS_DIR")
    if env:
        candidate = Path(env) / "ct2" / "ctranslate2"
        if candidate.is_dir():
            return candidate
    candidate = ROOT / "build" / "src" / "Release"
    if (candidate / "ctranslate2.dll").is_file():
        return candidate
    return Path(env) if env else candidate


def copy_packed(source: Path, dest: Path) -> dict:
    """Write `source` as a qCompress-compatible .qz file and return manifest fields."""
    dest.parent.mkdir(parents=True, exist_ok=True)
    data = source.read_bytes()
    packed = struct.pack(">I", len(data)) + zlib.compress(data, 6)
    dest.write_bytes(packed)
    return {
        "size": len(packed),
        "sha256": hashlib.sha256(packed).hexdigest(),
        "encoding": "qcompress",
        "installedSize": len(data),
        "installedSha256": hashlib.sha256(data).hexdigest(),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--models-dir", type=Path, default=default_models_dir())
    parser.add_argument("--runtime-dir", type=Path, default=default_runtime_dir())
    parser.add_argument("--out", type=Path, default=ROOT / "build" / "model-packages")
    parser.add_argument("--clean", action="store_true", help="delete --out first")
    args = parser.parse_args()

    models_dir: Path = args.models_dir
    runtime_dir: Path = args.runtime_dir
    out: Path = args.out

    if args.clean and out.exists():
        shutil.rmtree(out)

    components = []

    # 1) The shared CTranslate2 runtime (downloaded once, used by every language).
    runtime_files = []
    for name in ("ctranslate2.dll", "libiomp5md.dll"):
        src = runtime_dir / name
        if not src.is_file():
            print(f"missing runtime file: {src}", file=sys.stderr)
            return 1
        dst = out / "packages" / RUNTIME_ID / (name + ".qz")
        meta = copy_packed(src, dst)
        runtime_files.append(
            {
                "path": f"runtime/{name}",
                "url": f"packages/{RUNTIME_ID}/{name}.qz",
                **meta,
            }
        )
    components.append(
        {
            "id": RUNTIME_ID,
            "name": "本地翻译基础组件（CTranslate2 运行时）",
            "description": "本地翻译运行库，下载任一语言模型前自动安装，约 22 MB",
            "requires": [],
            "files": runtime_files,
        }
    )

    # 2) One component per language direction.
    missing = False
    for direction, name, description in DIRECTIONS:
        src_dir = models_dir / "translation" / direction
        files = []
        for file_name in MODEL_FILES:
            src = src_dir / file_name
            if not src.is_file():
                print(f"missing model file: {src}", file=sys.stderr)
                missing = True
                continue
            dst = out / "packages" / direction / (file_name + ".qz")
            meta = copy_packed(src, dst)
            files.append(
                {
                    "path": f"translation/{direction}/{file_name}",
                    "url": f"packages/{direction}/{file_name}.qz",
                    **meta,
                }
            )
        if not files:
            continue
        components.append(
            {
                "id": direction,
                "name": name,
                "description": description,
                "requires": [RUNTIME_ID],
                "files": files,
            }
        )
    if missing:
        print("some model files are missing; manifest would be incomplete", file=sys.stderr)
        return 1
    if len(components) != 1 + len(DIRECTIONS):
        print("not every language direction was packaged", file=sys.stderr)
        return 1

    manifest = {"version": 1, "components": components}
    out.mkdir(parents=True, exist_ok=True)
    (out / "manifest.json").write_text(
        json.dumps(manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8"
    )
    # Model card / license notes shown on the repository page. Kept in the
    # packaging folder so a --clean rebuild still gets the README.
    readme = Path(__file__).resolve().with_name("README.md")
    if not readme.is_file():
        print(f"missing README template: {readme}", file=sys.stderr)
        return 1
    shutil.copyfile(readme, out / "README.md")

    total = sum(f["size"] for c in components for f in c["files"])
    installed = sum(f["installedSize"] for c in components for f in c["files"])
    print(f"manifest: {out / 'manifest.json'}")
    for comp in components:
        comp_bytes = sum(f["size"] for f in comp["files"])
        comp_installed = sum(f["installedSize"] for f in comp["files"])
        print(
            f"  {comp['id']:<12} download {comp_bytes / 1e6:7.1f} MB"
            f"  (installed {comp_installed / 1e6:.1f} MB, {len(comp['files'])} files)"
        )
    print(
        f"total download: {total / 1e6:.1f} MB  (installed {installed / 1e6:.1f} MB) in {out}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
