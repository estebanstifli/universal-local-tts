#!/usr/bin/env python3
"""Generates catalog/models.json.

Development-time tool; the application never runs it. It joins three sources so that nothing in
the catalog is typed by hand twice:

  * catalog/sources.json   curation: which audio.cpp packages we ship entries for, licenses, aliases
  * audio.cpp model_specs  package files, languages, voice ids, capabilities
  * Hugging Face Hub API   file sizes and SHA-256 digests, pinned to a commit

Usage:
    python scripts/gen_catalog.py --audiocpp <audio.cpp checkout> [--offline]

With --offline the sizes and digests already present in catalog/models.json are kept, so the
catalog can be regenerated without network access after a curation-only change.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import subprocess
import sys
import urllib.parse
import urllib.request
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
HUB = "https://huggingface.co"
USER_AGENT = "universal-local-tts-catalog/1"

# Kokoro encodes language and gender in the voice id: <language letter><f|m>_<name>.
KOKORO_LANGUAGES = {
    "a": ("en-US", "en-us"),
    "b": ("en-GB", "en-gb"),
    "e": ("es-ES", "es"),
    "f": ("fr-FR", "fr-fr"),
    "h": ("hi-IN", "hi"),
    "i": ("it-IT", "it"),
    "j": ("ja-JP", "ja"),
    "p": ("pt-BR", "pt-br"),
    "z": ("zh-CN", "zh"),
}


def hub_json(url: str):
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(request, timeout=60) as response:
        return json.load(response)


def resolve_revision(repo: str, revision: str) -> str:
    """Turns a branch name into the commit it points at, so the catalog is reproducible."""
    data = hub_json(f"{HUB}/api/models/{repo}/revision/{urllib.parse.quote(revision, safe='')}")
    return data["sha"]


def hub_tree(repo: str, revision: str, directory: str) -> dict[str, dict]:
    url = f"{HUB}/api/models/{repo}/tree/{revision}"
    if directory:
        url += "/" + urllib.parse.quote(directory)
    entries = {}
    for entry in hub_json(url):
        if entry.get("type") == "file":
            entries[entry["path"]] = entry
    return entries


def hub_sha256(repo: str, revision: str, repo_path: str) -> tuple[int, str]:
    """Size and SHA-256 of a file the Hub keeps in git, where it only has a SHA-1 blob id."""
    url = f"{HUB}/{repo}/resolve/{revision}/{urllib.parse.quote(repo_path)}"
    request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    digest = hashlib.sha256()
    size = 0
    with urllib.request.urlopen(request, timeout=120) as response:
        while chunk := response.read(1 << 20):
            digest.update(chunk)
            size += len(chunk)
    return size, digest.hexdigest()


def preset_voices(source: dict, spec: dict) -> list[dict]:
    """One entry for each language of each preset voice: the engine has, say, ten voices that
    speak thirty languages, and a client that can only name a voice still has to choose both."""
    excluded = set(source.get("exclude_languages", []))
    tags = source.get("language_tags", {})
    genders = source.get("preset_genders", {})
    voices = []
    for language in spec.get("languages") or []:
        if language in excluded:
            continue
        for preset in spec_voice_ids(spec):
            voices.append({
                "id": f"{language}-{preset}",
                "engine_id": preset,
                "name": preset,
                "language": tags.get(language, language),
                "engine_language": language,
                "gender": genders.get(preset[0], ""),
            })
    return voices


def kokoro_voice(voice_id: str) -> dict:
    language, engine_language = KOKORO_LANGUAGES[voice_id[0]]
    gender = {"f": "female", "m": "male"}[voice_id[1]]
    return {
        "id": voice_id,
        "name": voice_id.split("_", 1)[1].replace("_", " ").title(),
        "language": language,
        "engine_language": engine_language,
        "gender": gender,
    }


def spec_voice_ids(spec: dict) -> list[str]:
    voices = (spec.get("ui") or {}).get("builtin_voices")
    if voices:
        return list(voices)
    for option in (spec.get("options") or {}).get("request", []):
        if option.get("name") == "voice_id" and option.get("values"):
            return list(option["values"])
    return []


def build_model(source: dict, audiocpp: Path, previous: dict | None, offline: bool, revisions: dict) -> dict:
    spec = json.loads((audiocpp / "model_specs" / f"{source['spec']}.json").read_text(encoding="utf-8"))
    package = next((p for p in spec["packages"] if p["id"] == source["package"]), None)
    if package is None:
        raise SystemExit(f"{source['id']}: audio.cpp has no package '{source['package']}'")
    download = dict((spec.get("package_defaults") or {}).get("download") or {})
    download.update(package.get("download") or {})
    repo = download["repo"]
    branch = download.get("revision", "main")
    strip = package.get("strip_prefix", "")
    target = package["target_directory"]

    def local_path(repo_path: str) -> str:
        relative = repo_path
        if strip and repo_path.startswith(strip + "/"):
            relative = repo_path[len(strip) + 1:]
        return f"{target}/{relative}"

    # Files of the same repository that audio.cpp's package leaves out, such as more voices.
    wanted = list(package["files"]) + list(source.get("extra_files", []))
    previous_files = {f["repo_path"]: f for f in ((previous or {}).get("download") or {}).get("files", [])}
    if offline:
        if not previous:
            raise SystemExit(f"{source['id']}: --offline needs an existing catalog entry")
        revision = previous["download"]["revision"]
        files = [dict(previous_files[path]) for path in wanted]
    else:
        key = (repo, branch)
        if key not in revisions:
            revisions[key] = resolve_revision(repo, branch)
        revision = revisions[key]
        files = []
        trees: dict[str, dict] = {}
        for repo_path in wanted:
            directory = repo_path.rsplit("/", 1)[0] if "/" in repo_path else ""
            if directory not in trees:
                trees[directory] = hub_tree(repo, revision, directory)
            entry = trees[directory].get(repo_path)
            if entry is None:
                raise SystemExit(f"{source['id']}: {repo}@{revision} has no file '{repo_path}'")
            lfs = entry.get("lfs") or {}
            size, sha256 = int(lfs.get("size") or entry["size"]), lfs.get("oid", "")
            if not sha256:
                # Git-LFS files expose their SHA-256. A small file kept in git only has a SHA-1
                # blob id, so it is fetched once here: the service installs nothing unpinned.
                size, sha256 = hub_sha256(repo, revision, repo_path)
            files.append({"repo_path": repo_path, "path": local_path(repo_path), "size": size, "sha256": sha256})

    entry_file = next((f for f in files if f["path"].endswith(".gguf")), files[0])

    scheme = source.get("voice_scheme", "explicit")
    if scheme == "kokoro":
        excluded = tuple(source.get("exclude_voice_prefixes", []))
        voices = [kokoro_voice(v) for v in spec_voice_ids(spec) if not v.startswith(excluded)]
    elif scheme == "presets_by_language":
        voices = preset_voices(source, spec)
    else:
        voices = source["voices"]
    voice_ids = {v["id"] for v in voices}
    if source["default_voice"] not in voice_ids:
        raise SystemExit(f"{source['id']}: default voice '{source['default_voice']}' is not in the voice list")
    for alias, target_voice in (source.get("voice_aliases") or {}).items():
        if target_voice not in voice_ids:
            raise SystemExit(f"{source['id']}: alias '{alias}' points at unknown voice '{target_voice}'")
    spec_languages = set(spec.get("languages") or [])
    for voice in voices:
        if voice["engine_language"] and spec_languages and voice["engine_language"] not in spec_languages:
            raise SystemExit(f"{source['id']}: audio.cpp does not list language '{voice['engine_language']}'")

    languages = sorted({v["language"] for v in voices})
    capabilities = spec.get("capabilities") or {}
    return {
        "id": source["id"],
        "name": source["name"],
        "description": source["description"],
        "family": spec["family"],
        "package_id": package["id"],
        "tier": source["tier"],
        "precision": package.get("precision", ""),
        "verified": bool(source.get("verified", False)),
        "license": source["license"],
        "sample_rate": source["sample_rate"],
        "languages": languages,
        "backends": source["backends"],
        "capabilities": {
            "streaming": "streaming" in (spec.get("modes") or []),
            "voice_cloning": "clone" in capabilities,
        },
        "max_chunk_chars": source.get("max_chunk_chars", 240),
        "max_chunk_chars_by_language": source.get("max_chunk_chars_by_language", {}),
        "download": {"repo": repo, "revision": revision, "files": files},
        "entry": entry_file["path"],
        "memory": source.get("memory", {"ram_mb": 0, "vram_mb": 0}),
        "default_voice": source["default_voice"],
        "voices": voices,
        "voice_aliases": source.get("voice_aliases", {}),
        "load_options": source.get("load_options", {}),
        "session_options": source.get("session_options", {}),
        "request_options": source.get("request_options", {}),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--audiocpp", required=True, type=Path, help="audio.cpp checkout to read model_specs from")
    parser.add_argument("--sources", type=Path, default=REPO_ROOT / "catalog" / "sources.json")
    parser.add_argument("--out", type=Path, default=REPO_ROOT / "catalog" / "models.json")
    parser.add_argument("--offline", action="store_true", help="keep sizes and digests from the existing catalog")
    args = parser.parse_args()

    sources = json.loads(args.sources.read_text(encoding="utf-8"))
    previous = {}
    if args.out.exists():
        previous = {m["id"]: m for m in json.loads(args.out.read_text(encoding="utf-8")).get("models", [])}

    try:
        commit = subprocess.run(["git", "-C", str(args.audiocpp), "rev-parse", "HEAD"], check=True,
                                capture_output=True, text=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        commit = "unknown"

    revisions: dict = {}
    models = [build_model(s, args.audiocpp, previous.get(s["id"]), args.offline, revisions) for s in sources["models"]]
    # A client may name a voice and nothing else, so one id never means two voices.
    owners: dict[str, str] = {}
    for model in models:
        for name in [voice["id"] for voice in model["voices"]] + list(model["voice_aliases"]):
            if owners.setdefault(name, model["id"]) != model["id"]:
                raise SystemExit(f"voice '{name}' is in both {owners[name]} and {model['id']}")
    catalog = {
        "schema_version": sources["schema_version"],
        "generated_by": "scripts/gen_catalog.py",
        "audiocpp_commit": commit,
        "default_model": sources["default_model"],
        "model_aliases": sources["model_aliases"],
        "models": models,
    }
    args.out.write_text(json.dumps(catalog, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    for model in models:
        size = sum(f["size"] for f in model["download"]["files"])
        print(f"{model['id']}: {len(model['voices'])} voices, {size / 1e6:.1f} MB, "
              f"revision {model['download']['revision'][:12]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
