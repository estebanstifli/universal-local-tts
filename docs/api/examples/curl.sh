#!/bin/sh
# Universal Local TTS from the command line with curl.
# The service must be running: `utts start`, or any `utts` command starts it.
#
#   sh curl.sh [base-url] [token-file]
#
# The token is only needed for the management calls at the end. `utts status` prints where the
# token file is.
set -eu

BASE="${1:-http://127.0.0.1:7701}"
TOKEN_FILE="${2:-}"

# What is installed, and which voices speak Spanish.
curl -sS "$BASE/v1/models"
echo
curl -sS "$BASE/api/voices?language=es"
echo

# A complete MP3 file, the OpenAI way: MP3 is what the API answers with unless told otherwise.
curl -sS "$BASE/v1/audio/speech" \
  -H "Content-Type: application/json" \
  -d '{"model": "kokoro", "input": "Hello from a local model.", "voice": "af_heart"}' \
  -o hello.mp3

# The same as an uncompressed WAV file.
curl -sS "$BASE/v1/audio/speech" \
  -H "Content-Type: application/json" \
  -d '{"model": "kokoro", "input": "Hello from a local model.", "voice": "af_heart", "response_format": "wav"}' \
  -o hello.wav

# Raw PCM as it is produced (16-bit little-endian mono; the rate is in the Content-Type header).
# The body must be UTF-8. It is read from standard input here because on Windows a command-line
# argument with accented letters reaches curl in the console's code page instead.
curl -sS -N "$BASE/v1/audio/speech" \
  -H "Content-Type: application/json" \
  --data-binary @- -D hola.headers -o hola.pcm <<'JSON'
{"input": "Hola, esto se envía mientras se sintetiza.", "voice": "ef_dora", "response_format": "pcm"}
JSON

# Management calls need the API token.
if [ -n "$TOKEN_FILE" ]; then
  TOKEN="$(tr -d '\r\n' < "$TOKEN_FILE")"
  curl -sS "$BASE/api/memory"
  echo
  curl -sS -X POST "$BASE/api/models/unload" \
    -H "Authorization: Bearer $TOKEN" -H "Content-Type: application/json" -d '{}'
  echo
fi
