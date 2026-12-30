#!/usr/bin/env python3
"""Generates catalog/models.json.

Development-time tool; the application never runs it. It joins these sources so that nothing in
the catalog is typed by hand twice:

  * catalog/sources.json        curation: the models this project has tried and describes itself
  * audio.cpp model_specs       package files, languages, voice ids, capabilities
  * audio.cpp model_licenses.md the license audio.cpp lists for each family
  * Hugging Face Hub API        file sizes and SHA-256 digests, pinned to a commit

The catalog has two kinds of entry. The curated ones come from sources.json: somebody of this
project synthesized speech with them and wrote their description, license and voices. The
generated ones are every other GGUF package of every audio.cpp family that synthesizes speech,
taken as audio.cpp describes them and marked "verified": false. Nothing about a family is written
here for them: what the specs do not say (which file the engine opens, whether the package has
voices of its own or needs a recording, its sample rate) the service finds out when it prepares
the model after downloading it. The one thing sources.json says about them is "left_out": the
packages, or whole families, that are known not to be a model on their own, each with its reason.

Either way, every file is pinned: the commit of its repository, its size and its SHA-256. The
service downloads nothing else.

Usage:
    python scripts/gen_catalog.py --audiocpp <audio.cpp checkout> [--offline] [--cache <file>]

With --offline the sizes and digests already present in catalog/models.json are kept, so the
catalog can be regenerated without network access after a curation-only change. --keep-curated
does that for the curated entries alone: the files this project tried stay the ones it tried.
--cache keeps what the Hub answered, so that a second run asks for nothing it already knows.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import re
import subprocess
import sys
import urllib.error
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


# ---- Generated entries: every other speech package of audio.cpp -----------------------------------

# audio.cpp writes most languages as codes and a few as English names. Nothing here belongs to a
# family: it is how a language is called.
LANGUAGE_NAMES = {
    "arabic": "ar", "bengali": "bn", "bulgarian": "bg", "cantonese": "yue", "catalan": "ca", "chinese": "zh",
    "croatian": "hr", "czech": "cs", "danish": "da", "dutch": "nl", "english": "en", "estonian": "et",
    "finnish": "fi", "french": "fr", "german": "de", "greek": "el", "hebrew": "he", "hindi": "hi",
    "hungarian": "hu", "indonesian": "id", "italian": "it", "japanese": "ja", "korean": "ko", "latvian": "lv",
    "lithuanian": "lt", "malay": "ms", "norwegian": "no", "persian": "fa", "polish": "pl", "portuguese": "pt",
    "romanian": "ro", "russian": "ru", "serbian": "sr", "slovak": "sk", "slovenian": "sl", "spanish": "es",
    "swahili": "sw", "swedish": "sv", "tagalog": "tl", "tamil": "ta", "thai": "th", "turkish": "tr",
    "ukrainian": "uk", "urdu": "ur", "vietnamese": "vi",
}


def language_tag(spelled: str) -> str:
    """The BCP 47 tag of a language as a spec spells it, or "" when it is not one language
    ("auto", "multilingual", "80+ languages") or a variety BCP 47 has no plain tag for."""
    name = LANGUAGE_NAMES.get(spelled.strip().lower())
    if name:
        return name
    parts = re.split(r"[-_]", spelled.strip())
    if not re.fullmatch(r"[A-Za-z]{2,3}", parts[0]) or parts[0].lower() in ("auto", "any"):
        return ""
    primary = parts[0].lower()
    if len(parts) == 1:
        return primary
    if len(parts) == 2 and re.fullmatch(r"[A-Za-z]{2}", parts[1]):
        return f"{primary}-{parts[1].upper()}"
    return ""


def package_languages(package: dict, family_languages: list[str]) -> list[str]:
    """The languages of a package. A spec lists those of the family, and some families have a
    package for each language: one whose id or name says languages of its family speaks those."""
    names = {code: name for name, code in LANGUAGE_NAMES.items()}
    words = set(re.split(r"[^a-z0-9]+", f"{package['id']} {package.get('display_name', '')}".lower()))
    named = [tag for tag in family_languages
             if tag.lower() in words or tag.lower().replace("-", "") in words or names.get(tag.split("-")[0], "") in words]
    return named or list(family_languages)


def model_id_of(package_id: str) -> str:
    return re.sub(r"[^a-z0-9]+", "-", package_id.lower()).strip("-")


def license_rows(text: str) -> dict[str, list[dict]]:
    """docs/model_licenses.md of audio.cpp: family -> the rows of its table."""
    table: dict[str, list[dict]] = {}
    plain = lambda cell: re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", cell).strip()
    for line in text.splitlines():
        if not line.startswith("| `"):
            continue
        cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
        family = re.match(r"`(\w+)`\s*(.*)", cells[0]) if len(cells) >= 6 else None
        if not family:
            continue
        link = re.search(r"\]\((https?://[^)]+)\)", cells[2])
        table.setdefault(family.group(1), []).append({
            "variant": family.group(2).strip("() "), "license": plain(cells[2]), "url": link.group(1) if link else "",
            "commercial_use": cells[3].lower(), "notes": plain(cells[4]), "checked": cells[5],
        })
    return table


def listed_license(rows: list[dict], repo: str) -> dict:
    """What audio.cpp lists, said as what it is: somebody else's reading, not checked here."""
    source = f"{HUB}/{repo}"
    if not rows:
        return {"spdx": "unknown", "url": source, "commercial_use": "unclear",
                "notes": "audio.cpp lists no license for this family. Read the terms at the source before using the model."}
    uses = {row["commercial_use"] for row in rows}
    names = list(dict.fromkeys(row["license"] for row in rows))
    use = uses.pop() if len(uses) == 1 else "unclear"
    if use not in ("yes", "no", "conditional"):
        use = "unclear"
    notes = "As audio.cpp lists it (docs/model_licenses.md); this project has not reviewed it. "
    if len(rows) > 1:
        notes += "The family has variants under different terms: " + "; ".join(
            f"{row['variant'] or 'the model'}: {row['license']}, commercial use {row['commercial_use']}" for row in rows) + ". "
    elif rows[0]["notes"]:
        notes += rows[0]["notes"].rstrip(".") + ". "
    notes += "Read the terms at the source before using the model."
    return {"spdx": names[0] if len(names) == 1 else "several", "url": rows[0]["url"] if len(rows) == 1 and rows[0]["url"] else source,
            "commercial_use": use, "notes": notes}


class Hub:
    """The Hub, asked once for each thing: what it answers is kept in a file between runs."""

    def __init__(self, cache_path: Path | None):
        self.path = cache_path
        self.data = {"revisions": {}, "trees": {}, "digests": {}}
        if cache_path and cache_path.exists():
            self.data.update(json.loads(cache_path.read_text(encoding="utf-8")))

    def save(self) -> None:
        if self.path:
            self.path.parent.mkdir(parents=True, exist_ok=True)
            self.path.write_text(json.dumps(self.data), encoding="utf-8", newline="\n")

    def revision(self, repo: str, branch: str) -> str:
        key = f"{repo}@{branch}"
        if key not in self.data["revisions"]:
            self.data["revisions"][key] = resolve_revision(repo, branch)
        return self.data["revisions"][key]

    def tree(self, repo: str, commit: str) -> dict[str, list]:
        """Every file of the repository at that commit: path -> [size, SHA-256 or ""]."""
        key = f"{repo}@{commit}"
        if key not in self.data["trees"]:
            files: dict[str, list] = {}
            url = f"{HUB}/api/models/{repo}/tree/{commit}?recursive=true&limit=1000"
            while url:
                request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
                with urllib.request.urlopen(request, timeout=120) as response:
                    for entry in json.load(response):
                        if entry.get("type") == "file":
                            lfs = entry.get("lfs") or {}
                            files[entry["path"]] = [int(lfs.get("size") or entry.get("size") or 0), lfs.get("oid", "")]
                    following = re.search(r'<([^>]+)>;\s*rel="next"', response.headers.get("Link") or "")
                url = following.group(1) if following else ""
            self.data["trees"][key] = files
            self.save()
        return self.data["trees"][key]

    def file(self, repo: str, commit: str, path: str) -> tuple[int, str] | None:
        entry = self.tree(repo, commit).get(path)
        if entry is None:
            return None
        size, sha256 = entry
        if not sha256:
            # A small file kept in git has only a SHA-1 blob id there: it is fetched once.
            key = f"{repo}@{commit}:{path}"
            if key not in self.data["digests"]:
                self.data["digests"][key] = list(hub_sha256(repo, commit, path))
            size, sha256 = self.data["digests"][key]
        return int(size), sha256


def spec_reference(spec: dict) -> tuple[bool, str]:
    """Whether the family speaks with the voice of a recording, and what it wants of the words
    said in it: "", "optional" or "required"."""
    capabilities = spec.get("capabilities") or {}
    takes = "clone" in (spec.get("tasks") or []) or any("speaker_reference" in (v or []) for v in capabilities.values())
    transcript = ""
    for option in (spec.get("options") or {}).get("request", []):
        if option.get("name") == "reference_text":
            transcript = "required" if option.get("required") else "optional"
    return takes, transcript if takes else ""


def generated_models(audiocpp: Path, curated: list[dict], previous: dict, offline: bool, hub: Hub, skipped: list[str],
                     left_out: list[dict]) -> list[dict]:
    licenses = license_rows((audiocpp / "docs" / "model_licenses.md").read_text(encoding="utf-8"))
    taken = {(model["family"], model["package_id"]) for model in curated}
    ids = {model["id"] for model in curated}
    models = []
    for spec_path in sorted((audiocpp / "model_specs").glob("*.json")):
        spec = json.loads(spec_path.read_text(encoding="utf-8"))
        if "tts" not in (spec.get("tasks") or []):
            continue
        family = spec.get("family") or spec_path.stem
        defaults = (spec.get("package_defaults") or {}).get("download") or {}
        takes_reference, transcript = spec_reference(spec)
        # BCP 47 tag -> the code the engine wants, in the order of the spec.
        language_codes: dict[str, str] = {}
        for spelled in spec.get("languages") or []:
            tag = language_tag(spelled)
            if tag:
                language_codes.setdefault(tag, spelled)
        for package in spec.get("packages", []):
            if package.get("format") != "gguf" or (family, package["id"]) in taken:
                continue
            download = dict(defaults)
            download.update(package.get("download") or {})
            model_id = model_id_of(package["id"])
            # What sources.json knows not to be a model on its own: a part that other packages need,
            # or a family whose model is spread over several packages.
            known = next((row for row in left_out if row["family"] == family
                          and row.get("package", package["id"]) == package["id"]), None)
            if known:
                skipped.append(f"{model_id}: {known['reason']}")
                continue
            if model_id in ids:
                raise SystemExit(f"{family}: package '{package['id']}' gives the id '{model_id}', which is taken")
            if download.get("gated"):
                skipped.append(f"{model_id}: its repository asks for an account that accepted its terms")
                continue
            repo = download.get("repo", "")
            strip = package.get("strip_prefix", "")
            target = package["target_directory"]

            def local_path(repo_path: str) -> str:
                relative = repo_path[len(strip) + 1:] if strip and repo_path.startswith(strip + "/") else repo_path
                return f"{target}/{relative}"

            old = previous.get(model_id)
            if offline:
                if not old or old.get("package_id") != package["id"]:
                    skipped.append(f"{model_id}: not in the catalog yet, and --offline cannot ask for its files")
                    continue
                revision, files = old["download"]["revision"], old["download"]["files"]
            else:
                try:
                    revision = hub.revision(repo, download.get("revision") or "main")
                    files = []
                    for repo_path in package["files"]:
                        found = hub.file(repo, revision, repo_path)
                        if found is None:
                            raise LookupError(f"{repo} has no file '{repo_path}'")
                        files.append({"repo_path": repo_path, "path": local_path(repo_path), "size": found[0], "sha256": found[1]})
                except (LookupError, urllib.error.URLError, TimeoutError) as error:
                    skipped.append(f"{model_id}: {error}")
                    continue
            # What the engine opens when nothing else is known: the first GGUF file of the package.
            entry = next((f["path"] for f in files if f["path"].lower().endswith(".gguf")), "")
            if not entry:
                skipped.append(f"{model_id}: the package has no GGUF file")
                continue
            ids.add(model_id)
            size = sum(f["size"] for f in files)
            languages = package_languages(package, list(language_codes))
            models.append({
                "id": model_id,
                "name": package.get("display_name") or model_id,
                "description": package.get("description") or spec.get("description", ""),
                "family": family,
                "package_id": package["id"],
                "tier": "light" if size < 1_000_000_000 else "heavy",
                "precision": package.get("precision", ""),
                "verified": False,
                "status": spec.get("status", ""),
                "license": listed_license(licenses.get(family, []), repo),
                "sample_rate": 0,
                "languages": languages,
                "language_codes": {tag: language_codes[tag] for tag in languages},
                "backends": [],
                "capabilities": {
                    "streaming": "streaming" in (spec.get("modes") or []),
                    "voice_cloning": takes_reference,
                    "reference_text": transcript,
                },
                "max_chunk_chars": 240,
                "max_chunk_chars_by_language": {},
                "download": {"repo": repo, "revision": revision, "files": files},
                "entry": entry,
                "memory": {"ram_mb": 0, "vram_mb": 0},
                "default_voice": "",
                "presets": spec_voice_ids(spec),
                "voices": [],
                "voice_aliases": {},
                "load_options": {},
                "session_options": {},
                "request_options": {},
            })
    return models


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--audiocpp", required=True, type=Path, help="audio.cpp checkout to read model_specs from")
    parser.add_argument("--sources", type=Path, default=REPO_ROOT / "catalog" / "sources.json")
    parser.add_argument("--out", type=Path, default=REPO_ROOT / "catalog" / "models.json")
    parser.add_argument("--offline", action="store_true", help="keep sizes and digests from the existing catalog")
    parser.add_argument("--cache", type=Path, help="a file that keeps what the Hub answered between runs")
    parser.add_argument("--keep-curated", action="store_true",
                        help="the curated entries keep the files the existing catalog pins; only the generated ones ask the Hub")
    parser.add_argument("--curated-only", action="store_true", help="leave out the entries generated from audio.cpp's specs")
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
    models = [build_model(s, args.audiocpp, previous.get(s["id"]), args.offline or args.keep_curated, revisions)
              for s in sources["models"]]
    # A client may name a voice and nothing else, so one id never means two voices.
    owners: dict[str, str] = {}
    for model in models:
        for name in [voice["id"] for voice in model["voices"]] + list(model["voice_aliases"]):
            if owners.setdefault(name, model["id"]) != model["id"]:
                raise SystemExit(f"voice '{name}' is in both {owners[name]} and {model['id']}")
    skipped: list[str] = []
    listed = []
    if not args.curated_only:
        hub = Hub(args.cache)
        try:
            listed = generated_models(args.audiocpp, models, previous, args.offline, hub, skipped,
                                          sources.get("left_out") or [])
        finally:
            hub.save()
    catalog = {
        "schema_version": sources["schema_version"],
        "generated_by": "scripts/gen_catalog.py",
        "audiocpp_commit": commit,
        "default_model": sources["default_model"],
        "model_aliases": sources["model_aliases"],
        "models": models + listed,
    }
    args.out.write_text(json.dumps(catalog, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    for model in models:
        size = sum(f["size"] for f in model["download"]["files"])
        print(f"{model['id']}: {len(model['voices'])} voices, {size / 1e6:.1f} MB, "
              f"revision {model['download']['revision'][:12]}")
    if listed:
        families = len({model["family"] for model in listed})
        size = sum(f["size"] for model in listed for f in model["download"]["files"])
        print(f"generated from audio.cpp's specs: {len(listed)} packages of {families} families, {size / 1e9:.0f} GB in all")
    for line in skipped:
        print(f"left out: {line}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
