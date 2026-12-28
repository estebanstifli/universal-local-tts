# System voices on macOS

Web research, with no Mac available. Each statement carries its origin: **[A]** Apple
documentation consulted, **[D]** reported by developers (repositories, CI, issues),
**[S]** not verified. None of this has been tested on hardware.

## Measured on a GitHub Actions runner (28 December 2026)

What follows was run, not read: macOS 15.8.3 on arm64, Xcode 16.4, on the `macos-15` runner,
with throwaway probes that are not part of the repository's main branch. It is marked **[M]**
below where it settles a point of the research. The runner is not a user's Mac: what it runs has
the Accessibility permission and full disk access, and everything was signed ad hoc, with no
Team ID.

A minimal provider extension (an `AVSpeechSynthesisProviderAudioUnit` subclass in
Objective-C++, built with `clang++` and no Xcode project, in an application bundle, both signed
ad hoc, the extension with `app-sandbox` and `application-groups`):

- **[M]** It is registered with `lsregister -f -R -trusted <app>`, `pluginkit -a <appex>` and
  `pluginkit -e use -i <id>`, and `pluginkit -m` lists it.
- **[M]** `say -v '?'` lists its voice at once, and `say -v <voice> -o out.aiff` writes the
  second of sound the extension rendered (the unit's format was 24 000 Hz mono Float32; `say`
  wrote the file at 22 050 Hz). The request brought
  `<speak><prosody>Hello from the probe.</prosody></speak>`.
- **[M]** The system creates the unit several times, in several processes, before anything is
  spoken, and asks `speechVoices` in some of them. A cancellation arrives before the first
  request.
- **[M]** `auval -v` fails a unit that does not describe its channels; that is not needed to
  speak, and a unit that sets `channelCapabilities` is expected to pass (not measured yet).

What the sandbox of that extension let it reach, with a helper program outside any sandbox
playing the service:

| From the extension | Result |
|---|---|
| The group container (`containerURLForSecurityApplicationGroupIdentifier`) | **[M]** `~/Library/Group Containers/<group>`: it reads what the helper wrote there and writes there |
| A Unix socket in the group container, on which the helper listens | **[M]** Connects, and the answer comes back |
| A Unix socket in `/tmp` | **[M]** `connect` fails with EPERM |
| TCP to 127.0.0.1 | **[M]** `connect` fails with EPERM |
| A Mach service named `<group>.svc`, of a launch agent of the user | **[M]** The lookup works, launchd starts the helper on that first message, and a reply with 96 000 bytes of data comes back |
| A Mach service with another name | **[M]** "Connection invalid" |

So audio can travel from a service outside the sandbox to the extension, over a Unix socket in
the group container or over XPC, and a launch agent can start that service on demand from inside
the sandbox. Not settled by this: whether a service without full disk access may open the group
container on macOS 15 without the user being asked (the helper inherited the runner's access),
and anything that depends on a Team ID.

Also measured there, for the reader: the system's hot keys (`RegisterEventHotKey`) need no
permission; two programs are both given the same combination unless both ask for it
"exclusively", in which case the second is refused; a typed function key is only taken for a hot
key when its event carries the `fn` flag. The selected text of another application is read
through `kAXSelectedTextAttribute` of the focused element of the application in front (asking
the system-wide element for the focused element failed there), and Command+C puts it on the
clipboard, both with the Accessibility permission.

## Structure that Apple requires

- **[A]** `AVSpeechSynthesisProviderAudioUnit : AUAudioUnit` exists since macOS 13.0 and iOS 16.0.
  Its voices reach `AVSpeechSynthesizer`, VoiceOver and Spoken Content. The page says: "Network
  access isn't allowed in speech synthesizers."
  ([reference](https://developer.apple.com/documentation/avfaudio/avspeechsynthesisprovideraudiounit))
- **[A]** The form is a host application plus an Audio Unit extension
  ([guide](https://developer.apple.com/documentation/avfaudio/creating-a-custom-speech-synthesizer)).
- **[A, via a copy of Apple's sample]** Info.plist of the extension:
  `NSExtensionPointIdentifier = com.apple.AudioUnit` and an `AudioComponents` of type `ausp` with
  a four-character subtype and manufacturer, `sandboxSafe` true and the tag
  `Speech Synthesizer`.
- **[A]** The extension carries `app-sandbox` and `application-groups`; the host application of
  the sample only `application-groups`, that is, it is not sandboxed.
- **[A]** `speechVoices`, `synthesizeSpeechRequest:`, `cancelSpeechRequest` and
  `internalRenderBlock` are overridden. The system owns the playback.
- **[A]** The request brings `ssmlRepresentation` and `voice`. Rate and pitch travel in the SSML.
- Apple does not document the audio format. Its sample uses 22 050 Hz mono Float32. **[D]** The
  Kokoro providers use 24 000 Hz.
- **[A]** Markers with `speechSynthesisOutputMetadataBlock` and `AVSpeechSynthesisMarker`.
- **[A]** Voices are published by writing the list to the `UserDefaults` of the app group and
  calling `AVSpeechSynthesisProviderVoice.updateSpeechVoices()`. The refresh takes "up to 30
  seconds".

## Sandbox and IPC with the central service

The decisive question is whether a sandboxed extension can talk to a per-user service outside the
sandbox.

- **[A]** The page of the app groups entitlement says: "In macOS, use app groups to
  enable IPC communication between two sandboxed apps, or between a sandboxed app and a
  nonsandboxed app"
  ([reference](https://developer.apple.com/documentation/bundleresources/entitlements/com.apple.security.application-groups)).
  Rules: the name of the Mach/XPC service is `<group id>.<name>`; Unix sockets must be in the
  group container, with paths of less than 104 bytes.
- **[A]** macOS 15 added group container protection: accessing it without a prompt to the user
  requires the entitlement and a group identifier that starts with the Team ID.

| Option | Status |
|---|---|
| Unix socket in the group container | **[D]** guidepup/voiceover uses it from an `ausp` extension, but its server is the sandboxed application and it does not return audio. With a service outside the sandbox, signing with a real Team ID is needed |
| Mach XPC service with the group prefix | **[A]** Documented rule. **[S]** No `ausp` extension that uses it was found |
| TCP on localhost | Contradicts Apple's "no network". Not recommended |
| Loading the model inside the extension | **[D]** It is what all real providers do; one with Kokoro reports 1 GB of resident memory |

**No project found transmits audio from an external service to the extension.** That part of our
design is new and can only be validated on a Mac.

## Signing and distribution

- **[D]** `pkd` rejects extensions without `app-sandbox`.
- **[D]** Ad hoc signed builds load locally: guidepup registers them in CI with
  `lsregister` and `pluginkit -e use`.
- **[A/D]** Distributing to other Macs requires Developer ID, hardened runtime and notarization,
  that is, the paid developer program.
- **[S]** An ad hoc build has no Team ID, so the behavior of the group with a service outside the
  sandbox on macOS 15+ is unknown.

## Where the voices appear and known problems

- **[A]** VoiceOver, Spoken Content and applications with `AVSpeechSynthesizer`.
- **[D]** `say -v '?'` lists the voice on the macOS 15 and 26 CI runners.
- **[S]** `NSSpeechSynthesizer`, deprecated since macOS 14.
- **[D]** Reported problems: voices that do not appear until the application is restarted or
  `speechsynthesisd` is killed; VoiceOver going back to the default voice with long texts; first
  audio between 0.5 and 4 s without streaming; the rate arrives only as `<prosody rate>` in the
  SSML.

## Reference projects

| Project | License | Notes |
|---|---|---|
| [espeak-ng/espeak-ng-ios-app](https://github.com/espeak-ng/espeak-ng-ios-app) | GPLv3 extension, MIT application | Swift, in-process library; the oldest |
| [piper-tts-apps/piper-app-apple](https://github.com/piper-tts-apps/piper-app-apple) | GPL-3.0 | Swift, in-process ONNX Runtime, streaming; the most complete |
| [guidepup/voiceover](https://github.com/guidepup/voiceover) | MIT | Only example of IPC from the extension, with CI scripts |
| [vicnaum/kokoro-tts-macos](https://github.com/vicnaum/kokoro-tts-macos) | MIT | Swift with MLX, word markers |
| [bocoup/apple-custom-speech-synthesizer](https://github.com/bocoup/apple-custom-speech-synthesizer) | Apple sample license | Copy of Apple's sample |

The old Speech Synthesis Manager plug-ins are deprecated and there is no indication that they
load on Apple Silicon. Nothing is built on them.

## C++, CMake and CI

- **[A]** The class has an Objective-C interface, so a subclass in Objective-C++ is valid.
  **[S]** All the examples found are Swift.
- **[A]** The Xcode generator of CMake has `XCODE_EMBED_APP_EXTENSIONS` since version 3.21.
  **[D]** JUCE builds AUv3 extensions this way. No `ausp` example with CMake was found.
- **[D]** CI can do more than build: register the extension, run
  `auval -v ausp <sub> <mfr>` and check `say`. It is unstable.

## Vehicle for the service

- **[A]** `SMAppService.agent(plistName:)` (macOS 13+) replaces installing plists in
  `~/Library/LaunchAgents` and requires user approval.
- A per-user LaunchAgent with `MachServices` is the right vehicle for the XPC service.
- **[S]** Access to Metal from the agent and availability at the login window.

## Recommended architecture

- Host application outside the sandbox, signed with Developer ID and notarized, which contains
  the sandboxed `ausp` extension (a thin adapter in Objective-C++), the service binary and the
  LaunchAgent plist.
- App group `<TeamID>.<short name>`.
- Main IPC: Mach XPC service `<group>.svc`, launched on demand. The transport is abstracted, with
  the Unix socket in the group container as the alternative.
- `speechVoices` reads a cached list from the `UserDefaults` of the group and never waits for the
  service.
- The extension parses the SSML, writes the PCM into a lock-free ring, delivers silence if audio
  is missing and forwards the cancellation.
- **Alternative if the IPC turns out to be unworkable**: load a lightweight model inside the
  extension with the audio.cpp library, accepting the duplicated copy of the model. It is what
  all existing projects do.

## Can only be resolved on real hardware

- The lookup of the group-prefixed Mach service from an `ausp` extension.
- The macOS 15+ container prompt for the service.
- The lifetime of the extension and how many instances the system creates.
- The latency with VoiceOver and its return to the default voice.
- The semantics of the marker positions.
- Metal from the agent.
- Gatekeeper and notarization.

## What can be claimed without testing

"Builds on the macOS runners" only if CI does it. "Compatible with VoiceOver" cannot be claimed
without a Mac.
