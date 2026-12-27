// Universal Local TTS from JavaScript (Node.js 18 or later; no packages needed).
//
//   node speak.mjs "Text to speak" [voice] [out.wav]
//
// The service must be running (`utts start`).
//
// From a web page the same fetch() call works only if the page's origin is listed in
// "rest_allowed_origins" in the service configuration; any other origin is refused.
import { writeFile } from 'node:fs/promises';

const BASE = 'http://127.0.0.1:7701';
const [text = 'Hello from JavaScript.', voice = '', out = 'speech.wav'] = process.argv.slice(2);

const voices = await (await fetch(`${BASE}/api/voices?language=en`)).json();
console.log(`${voices.voices.length} English voices, for example ${voices.voices.slice(0, 3).map((v) => v.id).join(', ')}`);

// stream: true makes the service send the WAV while it is still being synthesized.
const started = performance.now();
const response = await fetch(`${BASE}/v1/audio/speech`, {
  method: 'POST',
  headers: { 'Content-Type': 'application/json' },
  body: JSON.stringify({ input: text, ...(voice && { voice }), response_format: 'wav', stream: true }),
});
if (!response.ok) {
  const { error } = await response.json();
  throw new Error(`the service refused the request (${response.status}): ${error.message}`);
}

const chunks = [];
let firstAudioMs = null;
for await (const chunk of response.body) {
  firstAudioMs ??= performance.now() - started;
  chunks.push(chunk);  // a player would feed these to the audio output as they arrive
}
const wav = Buffer.concat(chunks);
// A streamed WAV cannot know its length in advance; fill the two size fields in before saving.
wav.writeUInt32LE(wav.length - 8, 4);
wav.writeUInt32LE(wav.length - 44, 40);
await writeFile(out, wav);

const seconds = (wav.length - 44) / 2 / Number(response.headers.get('X-UTTS-Sample-Rate'));
console.log(`${out}: ${seconds.toFixed(2)} s with voice ${response.headers.get('X-UTTS-Voice')}, ` +
            `first audio after ${firstAudioMs.toFixed(0)} ms`);
