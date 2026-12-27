#!/usr/bin/env python3
"""Universal Local TTS from Python, with the standard library only.

    python speak.py "Text to speak" [--voice ef_dora] [--out speech.wav] [--stream]

The service must be running (`utts start`). The file is MP3 when --out ends in .mp3 and WAV
otherwise. With --stream the audio is read as raw PCM while it is being synthesized and the time
to the first audio is printed.

The OpenAI client library works too, because the endpoint has the same shape:

    from openai import OpenAI
    client = OpenAI(base_url="http://127.0.0.1:7701/v1", api_key="unused")
    with client.audio.speech.with_streaming_response.create(
        model="kokoro", voice="af_heart", input="Hello!"
    ) as response:
        response.stream_to_file("hello.mp3")
"""

import argparse
import json
import time
import urllib.error
import urllib.request
import wave

BASE = "http://127.0.0.1:7701"


def post_speech(body: dict):
    request = urllib.request.Request(
        f"{BASE}/v1/audio/speech",
        data=json.dumps(body).encode("utf-8"),
        headers={"Content-Type": "application/json"},
    )
    try:
        return urllib.request.urlopen(request)
    except urllib.error.HTTPError as failure:
        # Errors come in OpenAI's envelope: {"error": {"message": ..., "code": ...}}
        message = json.loads(failure.read()).get("error", {}).get("message", failure.reason)
        raise SystemExit(f"the service refused the request ({failure.code}): {message}")
    except urllib.error.URLError as failure:
        raise SystemExit(f"cannot reach the service at {BASE}: {failure.reason}")


def main() -> None:
    parser = argparse.ArgumentParser(description="Speak text with Universal Local TTS")
    parser.add_argument("text")
    parser.add_argument("--voice", default="")
    parser.add_argument("--speed", type=float, default=1.0)
    parser.add_argument("--out", default="speech.wav")
    parser.add_argument("--stream", action="store_true", help="read raw PCM as it is synthesized")
    args = parser.parse_args()

    body = {"input": args.text, "speed": args.speed}
    if args.voice:
        body["voice"] = args.voice

    if not args.stream:
        # The format follows the name of the file; MP3 is also what the API answers with by default.
        body["response_format"] = "mp3" if args.out.lower().endswith(".mp3") else "wav"
        with post_speech(body) as response:
            audio = response.read()
            voice = response.headers.get("X-UTTS-Voice")
        with open(args.out, "wb") as file:
            file.write(audio)
        print(f"{args.out}: {len(audio)} bytes, voice {voice}")
        return

    body["response_format"] = "pcm"
    started = time.perf_counter()
    first_audio = None
    frames = 0
    with post_speech(body) as response:
        sample_rate = int(response.headers["X-UTTS-Sample-Rate"])
        with wave.open(args.out, "wb") as out:
            out.setnchannels(1)
            out.setsampwidth(2)
            out.setframerate(sample_rate)
            while True:
                chunk = response.read(4800)
                if not chunk:
                    break
                if first_audio is None:
                    first_audio = time.perf_counter() - started
                out.writeframesraw(chunk)  # a player would hand this to the audio device instead
                frames += len(chunk) // 2
    print(f"{args.out}: {frames / sample_rate:.2f} s of audio, first audio after {first_audio * 1000:.0f} ms")


if __name__ == "__main__":
    main()
