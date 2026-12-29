#!/usr/bin/env python3
"""Transcribes recordings with an ASR model of audio.cpp's catalog, through the C API.

A probe for the study in this folder, not part of the program: it is what "write the transcript
for me" would do with a recording the user adds to the voice folder, and it also serves to check
that a cloned voice says what it was asked to say.

Usage:
    python transcribe_probe.py --library <audiocpp.dll|.so|.dylib> --model <gguf or folder>
        [--family NAME] [--language CODE] [--threads N] <wav> [<wav> ...]
"""

from __future__ import annotations

import argparse
import array
import ctypes
import json
import sys
import time
import wave
from pathlib import Path

from clone_probe import BackendConfig, ModelConfig, check, load_library


def read_mono(path: Path) -> tuple[array.array, int]:
    with wave.open(str(path), "rb") as recording:
        if recording.getsampwidth() != 2:
            raise SystemExit("the probe reads 16-bit PCM recordings only")
        rate, channels = recording.getframerate(), recording.getnchannels()
        pcm = array.array("h", recording.readframes(recording.getnframes()))
    if sys.byteorder == "big":
        pcm.byteswap()
    frames = len(pcm) // channels
    return array.array("f", (sum(pcm[i * channels + c] for c in range(channels)) / (32768.0 * channels)
                             for i in range(frames))), rate


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--library", required=True, type=Path)
    parser.add_argument("--model", required=True, type=Path)
    parser.add_argument("--family", default="")
    parser.add_argument("--language", default="")
    parser.add_argument("--threads", type=int, default=8)
    parser.add_argument("recordings", nargs="+", type=Path)
    args = parser.parse_args()

    lib = load_library(args.library.resolve())
    lib.audiocpp_request_set_audio.restype = ctypes.c_int
    lib.audiocpp_request_set_audio.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_float), ctypes.c_size_t,
                                               ctypes.c_int, ctypes.c_int]
    lib.audiocpp_result_text.restype = ctypes.c_int
    lib.audiocpp_result_text.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_char_p),
                                         ctypes.POINTER(ctypes.c_char_p)]

    registry, model, session = ctypes.c_void_p(), ctypes.c_void_p(), ctypes.c_void_p()
    check(lib, lib.audiocpp_registry_create(None, ctypes.byref(registry)), "registry")
    config = ModelConfig(args.family.encode() or None, None, None, None)
    started = time.perf_counter()
    check(lib, lib.audiocpp_model_load(registry, str(args.model).encode(), ctypes.byref(config), None,
                                       ctypes.byref(model)), "load")
    backend = BackendConfig(b"cpu", 0, args.threads)
    check(lib, lib.audiocpp_session_create(model, b"asr", b"offline", ctypes.byref(backend), None,
                                           ctypes.byref(session)), "session")
    load_ms = round((time.perf_counter() - started) * 1000)

    for path in args.recordings:
        samples, rate = read_mono(path)
        request = lib.audiocpp_request_create()
        buffer = (ctypes.c_float * len(samples)).from_buffer(samples)
        check(lib, lib.audiocpp_request_set_audio(request, buffer, len(samples), rate, 1), "audio")
        if args.language:
            check(lib, lib.audiocpp_request_set_option(request, b"language", args.language.encode()), "language")
        result = ctypes.c_void_p()
        started = time.perf_counter()
        status = lib.audiocpp_session_run(session, request, ctypes.byref(result))
        elapsed = time.perf_counter() - started
        report = {"recording": path.name, "seconds": round(len(samples) / rate, 2), "asr_ms": round(elapsed * 1000),
                  "load_ms": load_ms}
        if status != 0:
            report["error"] = lib.audiocpp_last_error().decode("utf-8", "replace")
        else:
            text = ctypes.c_char_p()
            check(lib, lib.audiocpp_result_text(result, ctypes.byref(text), None), "text")
            report["text"] = (text.value or b"").decode("utf-8", "replace")
            lib.audiocpp_result_free(result)
        lib.audiocpp_request_free(request)
        print(json.dumps(report, ensure_ascii=False))

    lib.audiocpp_session_free(session)
    lib.audiocpp_model_free(model)
    lib.audiocpp_registry_free(registry)
    return 0


if __name__ == "__main__":
    sys.exit(main())
