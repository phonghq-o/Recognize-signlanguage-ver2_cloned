# Two-Way Conversation Vertical Slice

The home-screen **Conversation** application now has two runtime modes:

- **I Sign** keeps the interaction local. The existing TinyML/utterance pipeline
  commits recognized gesture words, displays the completed sentence, and queues
  the matching embedded PCM words for one-shot speaker playback.
- **Listen** records the ES8311 microphone while the green button is held,
  converts stereo I2S samples to mono 16-bit PCM in PSRAM, uploads the recording
  to the authenticated speech endpoint, displays the faithful transcript, and
  plays any returned tokens supported by the local animation pack.

The current animation pack is `sd-jpeg-en-v1`. It contains the verified
How2Sign daily-expression clips plus the selected WLASL A-word clips. The
backend only advertises tokens in that pack; unsupported concepts remain
readable as text and are never silently replaced by a different animation.

## Device flow

1. Open **Conversation** and select **Listen**.
2. Hold **Hold to listen** while another person speaks.
3. Release to stop recording and upload the raw PCM buffer.
4. The UI progresses through `Listening`, `Sending audio`, `Transcribing`, and
   `Animating`.
5. The original transcript and simplified display text remain visible after the
   animation is closed.

Recordings are mono PCM S16LE at 16 kHz, held temporarily in PSRAM, and freed
after the request completes or is cancelled. The firmware does not write them to
flash or SD storage.

## Development console

Serial-test builds expose these additional commands:

```text
speech-backend http://HOST:8000/v1/speech/interpret
listen start
listen stop
status
```

With `AURA_PROVIDER=fake`, every valid recording deterministically returns
`Hello. Can I help you?` with the installed `HELLO` animation sequence. This validates
the microphone, upload, authentication, parsing, UI, and animation path without
using an external provider.

With `AURA_PROVIDER=gemini`, the backend wraps the PCM as an in-memory WAV and
sends it as Gemini audio input. The provider is instructed to transcribe rather
than answer the speaker and may emit only tokens advertised by `sd-jpeg-en-v1`.

## Current limitations

- Five animations are a protocol demonstration, not full sign-language
  translation.
- The prototype uploads after push-to-talk release rather than streaming live
  audio.
- Direct sign speech is limited to the ten embedded gesture PCM assets.
- The serial-test build disables the normal PCM playback task, so direct speech
  playback requires a non-serial hardware build; Listen recording still works.
