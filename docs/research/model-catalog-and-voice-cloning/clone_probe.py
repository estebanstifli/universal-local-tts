#!/usr/bin/env python3
"""Speaks a text through audio.cpp's C API, with any family, on any backend: with a voice of a
voice folder, or with a preset voice of the model (--voice-id), or with the model's default.

A probe for the study in this folder, not part of the program. It does with ctypes what the
service's engine adapter would do, and it knows nothing about any family: what it sends is
decided by what the loaded model declares.

  * the voice is `<voice-dir>/<name>.wav`, and its transcript is the line `<name>|<transcript>`
    of `<voice-dir>/prompt_text` (the layout of audio.cpp's own `voice_dir`);
  * the recording goes in with audiocpp_request_set_voice_audio;
  * the transcript goes in as the request option `reference_text`, only when the model
    declares that option;
  * the session is created for the task `clon` when the model supports it, else for `tts`.

Usage:
    python clone_probe.py --library <audiocpp.dll|.so|.dylib> --model <gguf or folder>
        [--voice-dir <folder> --voice <name> | --voice-id ID] --text "..." --out <wav>
        [--family NAME] [--language CODE] [--backend cpu] [--threads N] [--task tts|clon]
        [--dll-dir FOLDER ...] [--no-transcript] [--runs N] [--request-option key=value ...] [--session-option key=value ...]
"""

from __future__ import annotations

import argparse
import array
import ctypes
import json
import os
import sys
import time
import wave
from pathlib import Path

REQUEST, SESSION, LOAD = 0, 1, 2


class ModelConfig(ctypes.Structure):
    _fields_ = [("family_hint", ctypes.c_char_p), ("config_id", ctypes.c_char_p),
                ("weight_id", ctypes.c_char_p), ("model_spec_override", ctypes.c_char_p)]


class BackendConfig(ctypes.Structure):
    _fields_ = [("backend", ctypes.c_char_p), ("device", ctypes.c_int), ("threads", ctypes.c_int)]


def load_library(path: Path) -> ctypes.CDLL:
    if hasattr(os, "add_dll_directory"):
        os.add_dll_directory(str(path.parent))
    lib = ctypes.CDLL(str(path))
    pointer, text, size = ctypes.c_void_p, ctypes.c_char_p, ctypes.c_size_t
    out_pointer, out_text = ctypes.POINTER(pointer), ctypes.POINTER(text)
    signatures = {
        "audiocpp_abi_version": (ctypes.c_uint32, []),
        "audiocpp_last_error": (text, []),
        "audiocpp_registry_create": (ctypes.c_int, [text, out_pointer]),
        "audiocpp_registry_free": (None, [pointer]),
        "audiocpp_model_load": (ctypes.c_int, [pointer, text, ctypes.POINTER(ModelConfig), pointer, out_pointer]),
        "audiocpp_model_free": (None, [pointer]),
        "audiocpp_options_create": (pointer, []),
        "audiocpp_options_set": (ctypes.c_int, [pointer, text, text]),
        "audiocpp_options_free": (None, [pointer]),
        "audiocpp_model_family": (text, [pointer]),
        "audiocpp_model_supports": (ctypes.c_int, [pointer, text, text]),
        "audiocpp_model_supports_speaker_reference": (ctypes.c_int, [pointer]),
        "audiocpp_model_language_count": (size, [pointer]),
        "audiocpp_model_language": (ctypes.c_int, [pointer, size, out_text]),
        "audiocpp_model_option_count": (size, [pointer, ctypes.c_int]),
        "audiocpp_model_option": (ctypes.c_int, [pointer, ctypes.c_int, size, out_text, out_text, out_text, out_text,
                                                 out_text, out_text, ctypes.POINTER(ctypes.c_int)]),
        "audiocpp_session_create": (ctypes.c_int, [pointer, text, text, ctypes.POINTER(BackendConfig), pointer,
                                                   out_pointer]),
        "audiocpp_session_free": (None, [pointer]),
        "audiocpp_session_run": (ctypes.c_int, [pointer, pointer, out_pointer]),
        "audiocpp_request_create": (pointer, []),
        "audiocpp_request_free": (None, [pointer]),
        "audiocpp_request_set_text": (ctypes.c_int, [pointer, text, text]),
        "audiocpp_request_set_voice_audio": (ctypes.c_int, [pointer, ctypes.POINTER(ctypes.c_float), size,
                                                            ctypes.c_int, ctypes.c_int]),
        "audiocpp_request_set_voice_id": (ctypes.c_int, [pointer, text]),
        "audiocpp_request_set_option": (ctypes.c_int, [pointer, text, text]),
        "audiocpp_session_backend": (ctypes.c_int, [pointer, out_text, ctypes.POINTER(ctypes.c_int), out_text,
                                                    out_text]),
        "audiocpp_result_free": (None, [pointer]),
        "audiocpp_result_audio": (ctypes.c_int, [pointer, ctypes.POINTER(ctypes.POINTER(ctypes.c_float)),
                                                 ctypes.POINTER(size), ctypes.POINTER(ctypes.c_int),
                                                 ctypes.POINTER(ctypes.c_int)]),
        "audiocpp_result_artifact_count": (size, [pointer]),
    }
    for name, (result, arguments) in signatures.items():
        function = getattr(lib, name)
        function.restype, function.argtypes = result, arguments
    return lib


def check(lib: ctypes.CDLL, status: int, what: str) -> None:
    if status != 0:
        raise SystemExit(f"{what}: status {status}: {lib.audiocpp_last_error().decode('utf-8', 'replace')}")


def read_voice(voice_dir: Path, name: str) -> tuple[array.array, int, int, str]:
    """A PCM16 recording as float samples, and its transcript ("" when the folder gives none)."""
    with wave.open(str(voice_dir / f"{name}.wav"), "rb") as recording:
        if recording.getsampwidth() != 2:
            raise SystemExit("the probe reads 16-bit PCM recordings only")
        rate, channels = recording.getframerate(), recording.getnchannels()
        pcm = array.array("h", recording.readframes(recording.getnframes()))
    if sys.byteorder == "big":
        pcm.byteswap()
    samples = array.array("f", (value / 32768.0 for value in pcm))
    transcript = ""
    prompts = voice_dir / "prompt_text"
    if prompts.exists():
        for line in prompts.read_text(encoding="utf-8").splitlines():
            key, separator, value = line.partition("|")
            if separator and key == name:
                transcript = value.strip()
    return samples, rate, channels, transcript


def options_of(lib: ctypes.CDLL, model: ctypes.c_void_p, scope: int) -> dict[str, bool]:
    """Name -> required, for the options the loaded model declares."""
    declared: dict[str, bool] = {}
    for index in range(lib.audiocpp_model_option_count(model, scope)):
        name, required = ctypes.c_char_p(), ctypes.c_int()
        if lib.audiocpp_model_option(model, scope, index, ctypes.byref(name), None, None, None, None, None,
                                     ctypes.byref(required)) == 0 and name.value:
            declared[name.value.decode()] = bool(required.value)
    return declared


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--library", required=True, type=Path)
    parser.add_argument("--model", required=True, type=Path)
    parser.add_argument("--family", default="")
    parser.add_argument("--voice-dir", type=Path)
    parser.add_argument("--voice", default="", help="a voice of --voice-dir")
    parser.add_argument("--voice-id", default="", help="a preset voice of the model")
    parser.add_argument("--text", required=True)
    parser.add_argument("--language", default="")
    parser.add_argument("--backend", default="cpu")
    parser.add_argument("--threads", type=int, default=8)
    parser.add_argument("--task", default="", help="tts or clon; by default clon when the model supports it")
    parser.add_argument("--no-transcript", action="store_true", help="send the recording without its transcript")
    parser.add_argument("--runs", type=int, default=2, help="the second run shows what the first one left cached")
    parser.add_argument("--request-option", action="append", default=[], metavar="key=value")
    parser.add_argument("--session-option", action="append", default=[], metavar="key=value")
    parser.add_argument("--dll-dir", action="append", default=[], type=Path,
                        help="Windows: a folder with libraries the engine library needs, such as CUDA's")
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    for folder in args.dll_dir:
        if hasattr(os, "add_dll_directory"):
            os.add_dll_directory(str(folder.resolve()))

    report: dict = {"model": args.model.name, "voice": args.voice, "backend": args.backend, "threads": args.threads}
    lib = load_library(args.library.resolve())
    abi = lib.audiocpp_abi_version()
    report["abi"] = f"{abi >> 16}.{(abi >> 8) & 0xFF}.{abi & 0xFF}"

    registry = ctypes.c_void_p()
    check(lib, lib.audiocpp_registry_create(None, ctypes.byref(registry)), "registry")
    config = ModelConfig(args.family.encode() or None, None, None, None)
    model = ctypes.c_void_p()
    started = time.perf_counter()
    check(lib, lib.audiocpp_model_load(registry, str(args.model).encode(), ctypes.byref(config), None,
                                       ctypes.byref(model)), "load")
    report["family"] = lib.audiocpp_model_family(model).decode()
    report["supports"] = {task: bool(lib.audiocpp_model_supports(model, task.encode(), b"offline"))
                          for task in ("tts", "clon")}
    report["supports_speaker_reference"] = bool(lib.audiocpp_model_supports_speaker_reference(model))
    languages = []
    for index in range(lib.audiocpp_model_language_count(model)):
        language = ctypes.c_char_p()
        if lib.audiocpp_model_language(model, index, ctypes.byref(language)) == 0 and language.value:
            languages.append(language.value.decode())
    report["languages"] = languages
    declared = options_of(lib, model, REQUEST)
    report["declares_reference_text"] = "reference_text" in declared
    report["reference_text_required"] = declared.get("reference_text", False)

    cloning = bool(args.voice_dir and args.voice)
    task = args.task or ("clon" if cloning and report["supports"]["clon"] else "tts")
    report["task"] = task
    backend = BackendConfig(args.backend.encode(), 0, args.threads)
    session_options = lib.audiocpp_options_create()
    for item in args.session_option:
        key, _, value = item.partition("=")
        check(lib, lib.audiocpp_options_set(session_options, key.encode(), value.encode("utf-8")), f"option {key}")
    session = ctypes.c_void_p()
    check(lib, lib.audiocpp_session_create(model, task.encode(), b"offline", ctypes.byref(backend), session_options,
                                           ctypes.byref(session)), "session")
    lib.audiocpp_options_free(session_options)
    used, device_name = ctypes.c_char_p(), ctypes.c_char_p()
    if lib.audiocpp_session_backend(session, ctypes.byref(used), None, ctypes.byref(device_name), None) == 0:
        report["backend_used"] = (used.value or b"").decode()
        report["device"] = (device_name.value or b"").decode("utf-8", "replace")
    report["load_ms"] = round((time.perf_counter() - started) * 1000)

    transcript, send_transcript = "", False
    if cloning:
        samples, rate, channels, transcript = read_voice(args.voice_dir, args.voice)
        frames = len(samples) // channels
        report["reference"] = {"seconds": round(frames / rate, 2), "sample_rate": rate, "channels": channels,
                               "transcript": bool(transcript)}
        send_transcript = bool(transcript) and report["declares_reference_text"] and not args.no_transcript
        report["transcript_sent"] = send_transcript

    request = lib.audiocpp_request_create()
    check(lib, lib.audiocpp_request_set_text(request, args.text.encode("utf-8"),
                                             args.language.encode() or None), "text")
    if cloning:
        buffer = (ctypes.c_float * len(samples)).from_buffer(samples)
        check(lib, lib.audiocpp_request_set_voice_audio(request, buffer, frames, rate, channels), "voice audio")
    elif args.voice_id:
        check(lib, lib.audiocpp_request_set_voice_id(request, args.voice_id.encode()), "voice id")
    if send_transcript:
        check(lib, lib.audiocpp_request_set_option(request, b"reference_text", transcript.encode("utf-8")),
              "reference_text")
    for item in args.request_option:
        key, _, value = item.partition("=")
        check(lib, lib.audiocpp_request_set_option(request, key.encode(), value.encode("utf-8")), f"option {key}")

    report["runs"] = []
    for _ in range(max(args.runs, 1)):
        result = ctypes.c_void_p()
        started = time.perf_counter()
        status = lib.audiocpp_session_run(session, request, ctypes.byref(result))
        elapsed = time.perf_counter() - started
        if status != 0:
            report["error"] = lib.audiocpp_last_error().decode("utf-8", "replace")
            break
        data, count = ctypes.POINTER(ctypes.c_float)(), ctypes.c_size_t()
        out_rate, out_channels = ctypes.c_int(), ctypes.c_int()
        check(lib, lib.audiocpp_result_audio(result, ctypes.byref(data), ctypes.byref(count), ctypes.byref(out_rate),
                                             ctypes.byref(out_channels)), "audio")
        total = count.value * max(out_channels.value, 1)
        seconds = count.value / out_rate.value
        report["runs"].append({"synth_ms": round(elapsed * 1000), "audio_s": round(seconds, 2),
                               "rtf": round(elapsed / seconds, 2) if seconds else None,
                               "artifacts": lib.audiocpp_result_artifact_count(result)})
        report["output"] = {"sample_rate": out_rate.value, "channels": out_channels.value}
        pcm = array.array("h", (max(-32768, min(32767, int(data[i] * 32767.0))) for i in range(total)))
        if sys.byteorder == "big":
            pcm.byteswap()
        args.out.parent.mkdir(parents=True, exist_ok=True)
        with wave.open(str(args.out), "wb") as output:
            output.setnchannels(max(out_channels.value, 1))
            output.setsampwidth(2)
            output.setframerate(out_rate.value)
            output.writeframes(pcm.tobytes())
        lib.audiocpp_result_free(result)

    lib.audiocpp_request_free(request)
    lib.audiocpp_session_free(session)
    lib.audiocpp_model_free(model)
    lib.audiocpp_registry_free(registry)
    print(json.dumps(report, ensure_ascii=False))
    return 1 if "error" in report else 0


if __name__ == "__main__":
    sys.exit(main())
