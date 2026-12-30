#!/usr/bin/env python3
"""Surveys the TTS part of audio.cpp's catalog for the study in this folder.

Nothing here is used by the program. It reads an audio.cpp checkout and, unless --offline is
given, asks the Hugging Face Hub for the size of every file a package names:

  * model_specs/*.json          families, tasks, capabilities, request options, packages
  * CMakeLists.txt              which build target carries each family
  * docs/model_licenses.md      license and commercial use of each family
  * Hugging Face Hub tree API   file sizes (cached in --cache, so a second run is offline)

It writes data/tts-catalog.json (everything, for whoever wants to query it) and
data/tts-catalog.md (the tables the study quotes).

Usage:
    python survey.py --audiocpp <audio.cpp checkout> [--cache <file>] [--offline]
"""

from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

HERE = Path(__file__).resolve().parent
HUB = "https://huggingface.co"
USER_AGENT = "tts-catalog-survey/1"

# The request option through which a family takes the transcript of the reference recording.
# VoxCPM's `prompt_text` is something else: the text of a recording to continue from.
TRANSCRIPT_OPTIONS = ("reference_text",)


def hub_tree(repo: str, revision: str) -> dict[str, int]:
    """Every file of a repository at a revision, with its size in bytes."""
    files: dict[str, int] = {}
    url = f"{HUB}/api/models/{repo}/tree/{urllib.parse.quote(revision, safe='')}?recursive=true&limit=1000"
    while url:
        request = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(request, timeout=60) as response:
            for entry in json.load(response):
                if entry.get("type") == "file":
                    files[entry["path"]] = int((entry.get("lfs") or {}).get("size") or entry.get("size") or 0)
            link = response.headers.get("Link") or ""
        following = re.search(r'<([^>]+)>;\s*rel="next"', link)
        url = following.group(1) if following else ""
    return files


def build_targets(cmake_text: str) -> dict[str, str]:
    """Family or alias -> the build target that carries it."""
    targets: dict[str, str] = {}
    for match in re.finditer(r"^audiocpp_add_model\((\w+)(.*?)^\)", cmake_text, re.S | re.M):
        name, body = match.group(1), match.group(2)
        targets[name] = name
        aliases = re.search(r"ALIASES\s+(.*?)(?=\n\s*(?:SOURCES|INCLUDES|LOADERS|DEPENDS|OBJECT_LIBRARIES)\b|\Z)", body, re.S)
        for alias in (aliases.group(1).split() if aliases else []):
            targets[alias] = name
    # A declaration whose closing parenthesis shares the last line is missed above.
    for name in re.findall(r"^audiocpp_add_model\((\w+)", cmake_text, re.M):
        targets.setdefault(name, name)
    return targets


def loader_families(audiocpp: Path, targets: dict[str, str]) -> dict[str, str]:
    """Families that share another family's build target: found by where their sources live."""
    extra: dict[str, str] = {}
    cmake_text = (audiocpp / "CMakeLists.txt").read_text(encoding="utf-8")
    for match in re.finditer(r"^audiocpp_add_model\((\w+)(.*?)(?=^audiocpp_add_model\(|\Z)", cmake_text, re.S | re.M):
        name, body = match.group(1), match.group(2)
        for family in set(re.findall(r"src/(?:community_models|models)/(\w+)/", body)):
            if family not in targets:
                extra[family] = name
    return extra


def licenses(text: str) -> dict[str, dict]:
    table: dict[str, dict] = {}
    for line in text.splitlines():
        if not line.startswith("| `"):
            continue
        cells = [cell.strip() for cell in line.strip().strip("|").split("|")]
        if len(cells) < 6:
            continue
        family = re.match(r"`(\w+)`\s*(.*)", cells[0])
        if not family:
            continue
        plain = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", cells[2])
        entry = {"variant": family.group(2).strip("() "), "license": plain, "commercial_use": cells[3].lower(),
                 "notes": re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", cells[4]), "checked": cells[5]}
        table.setdefault(family.group(1), {"rows": []})["rows"].append(entry)
    return table


def commercial(rows: list[dict]) -> str:
    values = {row["commercial_use"] for row in rows}
    if not values:
        return "not listed"
    return values.pop() if len(values) == 1 else "mixed"


def survey(audiocpp: Path, cache_path: Path | None, offline: bool) -> dict:
    cmake_text = (audiocpp / "CMakeLists.txt").read_text(encoding="utf-8")
    targets = build_targets(cmake_text)
    targets.update(loader_families(audiocpp, targets))
    license_table = licenses((audiocpp / "docs" / "model_licenses.md").read_text(encoding="utf-8"))
    cache: dict[str, dict[str, int]] = {}
    if cache_path and cache_path.exists():
        cache = json.loads(cache_path.read_text(encoding="utf-8"))

    all_specs = sorted((audiocpp / "model_specs").glob("*.json"))
    families = []
    for spec_path in all_specs:
        spec = json.loads(spec_path.read_text(encoding="utf-8"))
        if "tts" not in spec.get("tasks", []):
            continue
        capabilities = spec.get("capabilities") or {}
        request_options = {option["name"]: option for option in (spec.get("options") or {}).get("request", [])}
        transcript = next((name for name in TRANSCRIPT_OPTIONS if name in request_options), "")
        reference = "clone" in spec["tasks"] or "speaker_reference" in (capabilities.get("tts") or [])
        ui = spec.get("ui") or {}
        builtin = list(ui.get("builtin_voices") or [])
        if not builtin and (request_options.get("voice_id") or {}).get("values"):
            builtin = list(request_options["voice_id"]["values"])
        defaults = (spec.get("package_defaults") or {}).get("download") or {}
        packages = []
        for package in spec.get("packages", []):
            download = dict(defaults)
            download.update(package.get("download") or {})
            repo, revision = download.get("repo", ""), download.get("revision") or "main"
            key = f"{repo}@{revision}"
            size: int | None = None
            missing: list[str] = []
            if repo and key not in cache and not offline:
                try:
                    cache[key] = hub_tree(repo, revision)
                except (urllib.error.URLError, OSError, ValueError) as error:
                    print(f"  {key}: {error}", file=sys.stderr)
                    cache[key] = {}
            tree = cache.get(key)
            if tree:
                size = 0
                for path in package["files"]:
                    if path in tree:
                        size += tree[path]
                    else:
                        inside = [value for name, value in tree.items() if name.startswith(path.rstrip("/") + "/")]
                        if inside:
                            size += sum(inside)
                        else:
                            missing.append(path)
                if missing:
                    size = None
            packages.append({
                "id": package["id"], "name": package.get("display_name", ""), "format": package.get("format", ""),
                "precision": package.get("precision", ""), "default": bool(package.get("default")),
                "recommended": package["id"] == ui.get("recommended_package"), "repo": repo,
                "revision_pinned": bool(re.fullmatch(r"[0-9a-f]{40}", revision)), "gated": bool(download.get("gated")),
                "files": len(package["files"]), "bytes": size, "missing": missing,
            })
        rows = (license_table.get(spec["family"]) or {}).get("rows", [])
        families.append({
            "family": spec["family"], "name": spec.get("display_name", ""), "status": spec.get("status", ""),
            "build_target": targets.get(spec["family"], ""),
            "tasks": spec["tasks"], "streaming": "streaming" in spec.get("modes", []),
            "languages": spec.get("languages") or [],
            "speaker_reference": reference,
            "transcript_option": transcript,
            "transcript_required": bool(transcript and request_options[transcript].get("required")),
            "voice_design": "design" in spec["tasks"],
            "builtin_voices": len(builtin),
            "request_options": sorted(request_options),
            "runtime_tags": (spec.get("runtime") or {}).get("tags", []),
            "license": "; ".join(dict.fromkeys(row["license"] for row in rows)) or "not listed",
            "commercial_use": commercial(rows),
            "packages": packages,
        })
    if cache_path and not offline:
        cache_path.parent.mkdir(parents=True, exist_ok=True)
        cache_path.write_text(json.dumps(cache), encoding="utf-8")
    try:
        commit = subprocess.run(["git", "-C", str(audiocpp), "rev-parse", "HEAD"], check=True, capture_output=True,
                                text=True).stdout.strip()
    except (OSError, subprocess.CalledProcessError):
        commit = "unknown"
    return {"audiocpp_commit": commit, "specs": len(all_specs), "build_targets": len(set(targets.values())),
            "families": families}


def megabytes(size: int | None) -> str:
    if size is None:
        return "?"
    return f"{size / 1e9:.2f} GB" if size >= 1e9 else f"{size / 1e6:.0f} MB"


def language_cell(languages: list[str]) -> str:
    """The number of language codes, or the spec's own words when it gives no codes."""
    if languages and all(re.fullmatch(r"[a-z]{2,3}(-[A-Za-z0-9]+)*", language) for language in languages):
        return str(len(languages))
    return ", ".join(languages) or "?"


def smallest(family: dict) -> dict | None:
    known = [package for package in family["packages"] if package["bytes"] and package["format"] != "rknn"]
    return min(known, key=lambda package: package["bytes"]) if known else None


def pick(family: dict) -> dict | None:
    """The package audio.cpp recommends, or its default, when its size is known."""
    for flag in ("recommended", "default"):
        for package in family["packages"]:
            if package[flag] and package["bytes"]:
                return package
    return smallest(family)


def render(data: dict) -> str:
    families = data["families"]
    cloning = [family for family in families if family["speaker_reference"]]
    lines = [
        "# TTS families of audio.cpp's catalog",
        "",
        f"Generated by `survey.py` from audio.cpp at commit `{data['audiocpp_commit'][:12]}`; sizes are what the",
        "Hugging Face Hub reported when it ran. Do not edit by hand.",
        "",
        f"- Model specs in the checkout: {data['specs']}; build targets: {data['build_targets']}.",
        f"- Families with a `tts` task: {len(families)}, with {sum(len(f['packages']) for f in families)} packages.",
        f"- Families that take a speaker reference: {len(cloning)}.",
        "",
        "## Every TTS family",
        "",
        "Reference: `yes` when the family clones from a recording; `+text` when it also takes its",
        "transcript, `+text!` when it requires it. Languages: how many codes the spec lists, or its",
        "own words when it lists none. Voices: preset voices the spec lists. Package: the",
        "one audio.cpp recommends (or its default), and the smallest one when that is another.",
        "",
        "| Family | Status | Languages | Reference | Voices | Streaming | License | Commercial use | Packages | Recommended package | Smallest package |",
        "|---|---|---|---|---|---|---|---|---|---|---|",
    ]
    for family in families:
        reference = "no"
        if family["speaker_reference"]:
            reference = "yes"
            if family["transcript_option"]:
                reference += " +text" + ("!" if family["transcript_required"] else "")
        chosen, least = pick(family), smallest(family)
        chosen_text = f"`{chosen['id']}` {megabytes(chosen['bytes'])}" if chosen else "?"
        least_text = f"`{least['id']}` {megabytes(least['bytes'])}" if least and least is not chosen else ""
        lines.append(
            f"| `{family['family']}` | {family['status']} | {language_cell(family['languages'])} | {reference} | "
            f"{family['builtin_voices'] or ''} | {'yes' if family['streaming'] else ''} | {family['license']} | "
            f"{family['commercial_use']} | {len(family['packages'])} | {chosen_text} | {least_text} |")
    sized = [package["bytes"] for family in families for package in family["packages"] if package["bytes"]]
    unsized = [f"`{package['id']}`" for family in families for package in family["packages"] if not package["bytes"]]
    chosen_sizes = sorted(package["bytes"] for package in map(pick, families) if package)
    lines += [
        "",
        "## Download sizes",
        "",
        f"- Packages whose size is known: {len(sized)} of {len(sized) + len(unsized)}; together {megabytes(sum(sized))}.",
        f"- One package per family (the recommended one): {megabytes(sum(chosen_sizes))} for {len(chosen_sizes)} families;",
        f"  the smallest is {megabytes(chosen_sizes[0])}, the median {megabytes(chosen_sizes[len(chosen_sizes) // 2])},",
        f"  the largest {megabytes(chosen_sizes[-1])}.",
    ]
    for limit in (100e6, 500e6, 1e9, 2e9, 4e9):
        lines.append(f"- Families whose recommended package is under {megabytes(int(limit))}: "
                     f"{sum(1 for size in chosen_sizes if size < limit)}.")
    if unsized:
        lines += ["", "Packages whose size could not be read (a file the repository does not have, or a",
                  "repository that did not answer): " + ", ".join(unsized) + "."]
    lines += [
        "",
        "## Families that clone, by what they ask for",
        "",
        "| What the family takes | Families |",
        "|---|---|",
    ]
    groups = {
        "A recording and, optionally, its transcript": lambda f: f["transcript_option"] and not f["transcript_required"],
        "A recording and its transcript, required": lambda f: f["transcript_required"],
        "A recording only": lambda f: not f["transcript_option"],
    }
    for title, test in groups.items():
        names = ", ".join(f"`{family['family']}`" for family in cloning if test(family))
        lines.append(f"| {title} | {names} |")
    by_use: dict[str, list[str]] = {}
    for family in cloning:
        by_use.setdefault(family["commercial_use"], []).append(f"`{family['family']}`")
    lines += ["", "By commercial use of the weights:", ""]
    for use in sorted(by_use):
        lines.append(f"- **{use}** ({len(by_use[use])}): {', '.join(by_use[use])}")
    return "\n".join(lines) + "\n"


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--audiocpp", required=True, type=Path, help="audio.cpp checkout")
    parser.add_argument("--cache", type=Path, help="file that keeps what the Hub answered")
    parser.add_argument("--offline", action="store_true", help="do not ask the Hub; sizes come from --cache")
    parser.add_argument("--out", type=Path, default=HERE / "data")
    args = parser.parse_args()

    data = survey(args.audiocpp, args.cache, args.offline)
    args.out.mkdir(parents=True, exist_ok=True)
    (args.out / "tts-catalog.json").write_text(json.dumps(data, indent=1, ensure_ascii=False) + "\n",
                                               encoding="utf-8", newline="\n")
    (args.out / "tts-catalog.md").write_text(render(data), encoding="utf-8", newline="\n")
    families = data["families"]
    print(f"{len(families)} TTS families, {sum(len(f['packages']) for f in families)} packages, "
          f"{sum(1 for f in families if f['speaker_reference'])} take a speaker reference")
    return 0


if __name__ == "__main__":
    sys.exit(main())
