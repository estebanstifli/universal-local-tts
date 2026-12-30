#!/usr/bin/env python3
"""Downloads a model of the catalog into a models directory and verifies it.

Development-time helper until the service downloads models itself (phase 4 of PLAN.md). It reads
catalog/models.json, fetches each file of the model from the pinned Hugging Face revision, checks
size and SHA-256, and only then moves it into place.

Usage:
    python scripts/fetch_model.py [model-id] [--models-dir DIR] [--list] [--all]

--all fetches the models this project has tried ("verified" in the catalog), which is what the
tests want. The catalog also lists every other model of audio.cpp, hundreds of gigabytes of them:
those are fetched one at a time, by name.

Without --models-dir the files go to the service's default models directory:
    Windows  %LOCALAPPDATA%\\UniversalTTS\\models
    Linux    $XDG_DATA_HOME/universal-tts/models   (~/.local/share/universal-tts/models)
    macOS    ~/Library/Application Support/UniversalTTS/models
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import sys
import urllib.parse
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
HUB = "https://huggingface.co"
USER_AGENT = "universal-local-tts-fetch/1"


def default_models_dir() -> Path:
    if sys.platform == "win32":
        base = os.environ.get("LOCALAPPDATA") or str(Path.home() / "AppData" / "Local")
        return Path(base) / "UniversalTTS" / "models"
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / "UniversalTTS" / "models"
    base = os.environ.get("XDG_DATA_HOME") or str(Path.home() / ".local" / "share")
    return Path(base) / "universal-tts" / "models"


def sha256_of(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def fetch(url: str, target: Path, size: int) -> None:
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    done = 0
    with urllib.request.urlopen(request) as response, target.open("wb") as out:
        while True:
            block = response.read(1 << 20)
            if not block:
                break
            out.write(block)
            done += len(block)
            if size:
                print(f"\r  {done / 1e6:7.1f} / {size / 1e6:.1f} MB", end="", flush=True)
    print()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("model", nargs="?", help="catalog model id (default: the catalog's default model)")
    parser.add_argument("--models-dir", type=Path, default=None)
    parser.add_argument("--catalog", type=Path, default=REPO_ROOT / "catalog" / "models.json")
    parser.add_argument("--list", action="store_true", help="list the models of the catalog and exit")
    parser.add_argument("--all", action="store_true",
                        help="fetch every model of the catalog that this project has tried, as the tests in CI want")
    args = parser.parse_args()

    catalog = json.loads(args.catalog.read_text(encoding="utf-8"))
    models = {model["id"]: model for model in catalog["models"]}
    if args.list:
        width = max(len(model_id) for model_id in models)
        for model in models.values():
            total = sum(file["size"] for file in model["download"]["files"])
            tried = "tried" if model.get("verified") else "     "
            print(f"{model['id']:{width}s} {total / 1e6:9.1f} MB  {tried}  {model['license']['spdx']:22s} {model['name']}")
        return 0

    models_dir = args.models_dir or default_models_dir()
    if args.all:
        for model in models.values():
            if not model.get("verified"):
                continue
            result = fetch_model(model, models_dir)
            if result != 0:
                return result
    else:
        model_id = args.model or catalog.get("default_model", "")
        model = models.get(model_id)
        if model is None:
            print(f"unknown model '{model_id}'. Known: {', '.join(models)}", file=sys.stderr)
            return 2
        result = fetch_model(model, models_dir)
        if result != 0:
            return result
    print("done. If the service is running: utts refresh")
    return 0


def fetch_model(model: dict, models_dir: Path) -> int:
    download = model["download"]
    print(f"{model['name']} ({model['license']['spdx']}) -> {models_dir}")

    for file in download["files"]:
        target = models_dir / file["path"]
        if target.exists() and target.stat().st_size == file["size"] and (
            not file["sha256"] or sha256_of(target) == file["sha256"]
        ):
            print(f"  {file['path']}: already there, verified")
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        partial = target.with_name(target.name + ".part")
        url = f"{HUB}/{download['repo']}/resolve/{download['revision']}/{urllib.parse.quote(file['repo_path'])}"
        print(f"  {file['path']}")
        fetch(url, partial, file["size"])
        if partial.stat().st_size != file["size"]:
            partial.unlink()
            print(f"  size mismatch for {file['path']}", file=sys.stderr)
            return 1
        if file["sha256"] and sha256_of(partial) != file["sha256"]:
            partial.unlink()
            print(f"  SHA-256 mismatch for {file['path']}: the download was discarded", file=sys.stderr)
            return 1
        os.replace(partial, target)
        print("  verified" if file["sha256"] else "  size checked (this file has no pinned SHA-256)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
