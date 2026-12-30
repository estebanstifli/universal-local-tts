#!/usr/bin/env python3
"""Makes the recordings that ship with the program in voices/.

Development-time tool; the application never runs it.

A model that clones a voice says nothing until it is given a recording of somebody speaking.
So that such a model speaks as soon as it is installed, the program brings a few recordings of
its own. Nobody was recorded for them: they are spoken by Kokoro, the model of the catalog that
has voices of its own, through this program's own command line. That gives clean speech whose
words are known to the letter, in each language Kokoro speaks well, and audio this project may
hand on (Kokoro's weights are Apache-2.0).

The folder has the layout of the voice store (core/include/utts/core/models/voice_store.h):
<name>.wav, the words of each in prompt_text, and <name>.json with the name, the language and
the gender.

Usage:
    python scripts/make-reference-voices.py --utts <path to utts> [--out voices]

It talks to the service that `utts` reaches, which needs the model kokoro-82m installed. To
keep it away from a service that is in use, set UTTS_ENDPOINT and UTTS_DATA_DIR as for any
other trial.
"""

from __future__ import annotations

import argparse
import json
import subprocess
import sys
import wave
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent
MODEL = "kokoro-82m"

# The same scene in every language: two clauses, some seven seconds, no names and no numbers
# written as digits, so that what is heard is what is written. Only the languages in which the
# result could be checked are here: each recording was given to a speech recognizer (Canary,
# through audio.cpp), which wrote back the words below. Kokoro speaks Italian and Portuguese
# too, and that recognizer does not understand them.
VOICES = [
    {"id": "kokoro-heart", "voice": "af_heart", "name": "Heart", "language": "en-US", "gender": "female",
     "text": "The morning train left the station a little after seven, and by the time it reached the coast "
             "the sun was already warm on the water."},
    {"id": "kokoro-michael", "voice": "am_michael", "name": "Michael", "language": "en-US", "gender": "male",
     "text": "The morning train left the station a little after seven, and by the time it reached the coast "
             "the sun was already warm on the water."},
    {"id": "kokoro-emma", "voice": "bf_emma", "name": "Emma", "language": "en-GB", "gender": "female",
     "text": "The morning train left the station a little after seven, and by the time it reached the coast "
             "the sun was already warm on the water."},
    {"id": "kokoro-dora", "voice": "ef_dora", "name": "Dora", "language": "es-ES", "gender": "female",
     "text": "El tren de la mañana salió de la estación poco después de las siete, y cuando llegó a la costa "
             "el sol ya calentaba el agua."},
    {"id": "kokoro-alex", "voice": "em_alex", "name": "Alex", "language": "es-ES", "gender": "male",
     "text": "El tren de la mañana salió de la estación poco después de las siete, y cuando llegó a la costa "
             "el sol ya calentaba el agua."},
    {"id": "kokoro-siwis", "voice": "ff_siwis", "name": "Siwis", "language": "fr-FR", "gender": "female",
     "text": "Le train du matin a quitté la gare un peu après sept heures, et quand il est arrivé sur la côte, "
             "le soleil brillait déjà sur la mer."},
]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--utts", required=True, type=Path, help="the utts command line of a build of this project")
    parser.add_argument("--out", type=Path, default=REPO_ROOT / "voices")
    args = parser.parse_args()

    args.out.mkdir(parents=True, exist_ok=True)
    lines = []
    for voice in VOICES:
        target = args.out / f"{voice['id']}.wav"
        done = subprocess.run([str(args.utts), "speak", "-m", MODEL, "-v", voice["voice"], "--no-play", "-o", str(target),
                               voice["text"]], capture_output=True, text=True, encoding="utf-8")
        if done.returncode != 0:
            print(f"{voice['id']}: utts ended with {done.returncode}: {done.stderr.strip()}", file=sys.stderr)
            return 1
        with wave.open(str(target), "rb") as audio:
            seconds = audio.getnframes() / audio.getframerate()
            described = f"{audio.getframerate()} Hz, {audio.getnchannels()} channel(s), {seconds:.1f} s"
        (args.out / f"{voice['id']}.json").write_text(json.dumps({
            "name": voice["name"],
            "language": voice["language"],
            "gender": voice["gender"],
            "source": f"Synthesized with the model {MODEL}, voice {voice['voice']}. Nobody was recorded.",
        }, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
        lines.append(f"{voice['id']}|{voice['text']}")
        print(f"{voice['id']}: {described}")
    (args.out / "prompt_text").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
