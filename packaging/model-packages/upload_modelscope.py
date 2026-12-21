#!/usr/bin/env python3
"""Upload the staged AIShot model packages to a ModelScope (魔搭社区) repo.

Requires: pip install modelscope

Usage:
    python packaging/model-packages/upload_modelscope.py --token ms-xxxx
    python packaging/model-packages/upload_modelscope.py --token ms-xxxx --repo your-name/aishot-models

The token is read from --token or MODELSCOPE_API_TOKEN / MODELSCOPE_SDK_TOKEN.
If --repo is omitted the repo "<login>/aishot-models" is created (public) or
reused. When the upload finishes the script prints the base URL and the
manifest URL; put the base URL into translatePackagesUrl (or
AISHOT_TRANSLATE_PACKAGES_URL while testing).
"""

from __future__ import annotations

import argparse
import json
import os
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
DEFAULT_DIR = ROOT / "build" / "model-packages"
DEFAULT_REPO_NAME = "aishot-models"


def validate_stage(folder: Path) -> list[str]:
    """Only manifest.json, README.md and the .qz files listed in manifest.json.

    Refuses to upload if the staged folder contains anything else (local notes,
    logs, config files, temporary data), so personal information can never be
    published by accident. The SDK's own `.ms_upload_cache` directory is an
    internal upload cache and is ignored (not part of the repo). Returns the
    list of files that will be uploaded.
    """
    manifest = json.loads((folder / "manifest.json").read_text(encoding="utf-8"))
    expected = {"manifest.json", "README.md"}
    for component in manifest.get("components", []):
        for entry in component.get("files", []):
            expected.add(entry["url"])

    actual: set[str] = set()
    for root, dirs, files in os.walk(folder):
        dirs[:] = [d for d in dirs if d != ".ms_upload_cache"]
        for name in files:
            rel = (Path(root) / name).relative_to(folder).as_posix()
            if rel == ".ms_upload_cache" or rel.startswith(".ms_upload_cache/"):
                continue
            actual.add(rel)

    extra = sorted(actual - expected)
    missing = sorted(expected - actual)
    if extra:
        raise ValueError(
            "staged folder contains files not covered by the whitelist "
            "(refusing to upload): " + ", ".join(extra)
        )
    if missing:
        raise ValueError(
            "staged folder is missing files listed in manifest.json: "
            + ", ".join(missing)
        )
    return sorted(actual)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dir", type=Path, default=DEFAULT_DIR,
                        help="staged folder containing manifest.json and packages/")
    parser.add_argument("--token", default=os.environ.get("MODELSCOPE_API_TOKEN")
                        or os.environ.get("MODELSCOPE_SDK_TOKEN"),
                        help="ModelScope access token (or set MODELSCOPE_API_TOKEN)")
    parser.add_argument("--repo", default=None,
                        help="owner/name; defaults to <your-login>/aishot-models")
    parser.add_argument("--revision", default="master")
    parser.add_argument("--private", action="store_true",
                        help="create the repo as private (default: public)")
    args = parser.parse_args()

    if not args.token:
        print("missing token: pass --token or set MODELSCOPE_API_TOKEN", file=sys.stderr)
        return 2
    folder = args.dir
    if not (folder / "manifest.json").is_file() or not (folder / "packages").is_dir():
        print(f"{folder} does not look like a staged package folder; run build.py first",
              file=sys.stderr)
        return 2
    try:
        staged_files = validate_stage(folder)
    except (OSError, ValueError, KeyError) as exc:
        print(f"upload check failed: {exc}", file=sys.stderr)
        return 2
    print(f"upload whitelist: {len(staged_files)} files "
          f"(manifest.json, README.md, {len(staged_files) - 2} packages)")

    try:
        from modelscope_hub.api import HubApi
    except ImportError as exc:  # pragma: no cover
        print(f"modelscope is not installed: {exc}\nRun: python -m pip install modelscope",
              file=sys.stderr)
        return 2

    api = HubApi(token=args.token)
    try:
        user = api.whoami()
    except Exception as exc:
        print(f"token login failed: {exc}", file=sys.stderr)
        return 1
    username = getattr(user, "username", None) or (
        user.get("username") if isinstance(user, dict) else None)
    if not username:
        print(f"could not read username from whoami result: {user!r}", file=sys.stderr)
        return 1
    repo_id = args.repo or f"{username}/{DEFAULT_REPO_NAME}"
    print(f"account: {username}\nrepo:    {repo_id}")

    exists = False
    try:
        exists = bool(api.repo_exists(repo_id, "model"))
    except Exception as exc:
        print(f"repo lookup warning: {exc}", file=sys.stderr)
    if not exists:
        visibility = "private" if args.private else "public"
        try:
            api.create_repo(
                repo_id,
                repo_type="model",
                visibility=visibility,
                chinese_name="AIShot 本地翻译模型",
                description="AIShot 本地 OCR/翻译组件：CTranslate2 运行时与 "
                            "OPUS-MT 中英日四方向 INT8 模型（按需下载，manifest.json 见仓库根目录）",
            )
            print(f"created repo ({visibility})")
        except Exception as exc:
            if "exist" not in str(exc).lower():
                print(f"create_repo failed: {exc}", file=sys.stderr)
                return 1
            print("repo already exists, reusing it")

    try:
        api.upload_folder(
            repo_id,
            "model",
            str(folder),
            revision=args.revision,
            commit_message="Update AIShot translation packages",
        )
    except Exception as exc:
        print(f"upload failed: {exc}", file=sys.stderr)
        return 1

    base = f"https://www.modelscope.cn/models/{repo_id}/resolve/{args.revision}/"
    print("\nupload finished")
    print(f"repo page:    https://www.modelscope.cn/models/{repo_id}")
    print(f"base URL:     {base}")
    print(f"manifest URL: {base}manifest.json")
    print(f"\nset translatePackagesUrl = {base}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
