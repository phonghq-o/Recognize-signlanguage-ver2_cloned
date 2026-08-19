# Text-to-animation proof of concept

## What it does

The device now converts supported words in a completed chatbot response into a
local sequence of animated avatar motions. The first vocabulary is:

- `HELLO`
- `YES`
- `NO`
- `HELP`
- `THANKS`

Aliases are accepted. For example, `hi` maps to `HELLO`, `okay` maps to `YES`,
`assist` maps to `HELP`, and `thank` maps to `THANKS`. Unknown words are skipped
without stopping playback.

These five motions prove the firmware and UI pipeline. They are not yet
linguistically validated ASL or VSL animations. A fluent signer must review or
replace the motion data before the product describes them as sign-language
translation.

## Runtime flow

1. `services_chat.cpp` continues to stream assistant text normally.
2. `ai_app.c` accumulates the text in the existing assistant message.
3. On `CHAT_UI_EVENT_ASSISTANT_DONE`, the complete text is passed to
   `sign_animation_player_play_text()`.
4. The player lowercases and tokenizes the response, maps known aliases, and
   queues up to 24 supported signs in source order.
5. A modal interpreter panel plays each local keyframe sequence at a 33 ms
   timer cadence.
6. `Skip`, `Replay`, and `Close` remain entirely on the LVGL task.

The player interface intentionally hides the animation source. A future
SD-card/MJPEG implementation can replace the keyframe renderer without changing
the backend or chat transport.

## Testing without the backend

This requires a build with `CONFIG_AURA_SERIAL_CHAT_TEST=y`.

After flashing and opening the serial monitor, enter:

```text
animate hello yes no help thanks
```

The command posts an event to the LCD queue; it never calls LVGL from the serial
task. The AMOLED should show five motions in order, followed by `Finished` and a
`Replay` button.

Aliases and unknown-word filtering can be checked with:

```text
animate hi unknown okay assist thank
```

## Testing through the chatbot

Use the existing backend and send a prompt that produces known vocabulary, for
example:

```text
send Reply exactly: hello yes no help thanks
```

The assistant response still appears as text. Once the backend sends the `done`
event, any supported words in that response play automatically. Responses with
no supported words remain text-only during this five-word prototype.

## Resource profile

- No SD card or filesystem access.
- No video/image decoder.
- No full-frame animation buffer.
- One queue of 24 animation IDs.
- Small fixed keyframe tables in firmware flash.
- Existing LVGL objects are repositioned at approximately 30 FPS.

This keeps the first integration isolated from SD-card pin assignment, FATFS,
decoder performance, and large PSRAM buffers. Those concerns can be introduced
after the end-to-end behavior is accepted.
