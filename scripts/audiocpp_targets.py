#!/usr/bin/env python3
"""Names the audio.cpp build targets that carry every model family of a task.

The engine library is built with the families it is asked for (AUDIOCPP_MODELS). This asks the
checkout itself which ones speak, so that a family audio.cpp adds is built without anybody
writing its name here:

  * model_specs/*.json   which families do the task ("tts")
  * CMakeLists.txt       which build target carries each family: its own, the one it is an
                         alias of, or the one whose sources include its folder

It prints the targets on one line, separated by commas, as build-audiocpp expects them.

Usage:
    python scripts/audiocpp_targets.py --source <audio.cpp checkout> [--task tts] [--families]
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

DECLARATION = re.compile(r"^audiocpp_add_model\((\w+)(.*?)(?=^audiocpp_add_model\(|\Z)", re.S | re.M)
KEYWORDS = "SOURCES|INCLUDES|LOADERS|ALIASES|DEPENDS|OBJECT_LIBRARIES"


def family_targets(cmake_text: str) -> dict[str, str]:
    """Family, alias or source folder -> the build target that carries it."""
    targets: dict[str, str] = {}
    blocks = [(match.group(1), match.group(2)) for match in DECLARATION.finditer(cmake_text)]
    for name, _ in blocks:
        targets[name] = name
    for name, body in blocks:
        # The declaration ends at the first parenthesis that closes it; what follows in the
        # block is other CMake code.
        declaration = body.split("\n)", 1)[0]
        aliases = re.search(rf"\bALIASES\s+(.*?)(?=\b(?:{KEYWORDS})\b|\Z)", declaration, re.S)
        for alias in (aliases.group(1).replace(")", " ").split() if aliases else []):
            targets.setdefault(alias, name)
    for name, body in blocks:
        declaration = body.split("\n)", 1)[0]
        for folder in sorted(set(re.findall(r"src/(?:community_models|models)/(\w+)/", declaration))):
            targets.setdefault(folder, name)
    return targets


def families_of(source: Path, task: str) -> list[str]:
    families = []
    for spec_path in sorted((source / "model_specs").glob("*.json")):
        spec = json.loads(spec_path.read_text(encoding="utf-8"))
        if task in (spec.get("tasks") or []):
            families.append(spec.get("family") or spec_path.stem)
    return families


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--source", required=True, type=Path, help="an audio.cpp checkout")
    parser.add_argument("--task", default="tts")
    parser.add_argument("--families", action="store_true", help="print the families, one per line, with their target")
    args = parser.parse_args()

    if not (args.source / "model_specs").is_dir():
        print(f"no model_specs folder in {args.source}", file=sys.stderr)
        return 1
    targets = family_targets((args.source / "CMakeLists.txt").read_text(encoding="utf-8"))
    families = families_of(args.source, args.task)
    unknown = [family for family in families if family not in targets]
    if unknown:
        # Better to stop than to build a library that silently lacks a family.
        print(f"no build target found for: {', '.join(unknown)}", file=sys.stderr)
        return 1
    if not families:
        print(f"no family does '{args.task}' in {args.source}", file=sys.stderr)
        return 1
    if args.families:
        for family in families:
            print(f"{family}\t{targets[family]}")
        return 0
    print(",".join(sorted({targets[family] for family in families})))
    return 0


if __name__ == "__main__":
    sys.exit(main())
