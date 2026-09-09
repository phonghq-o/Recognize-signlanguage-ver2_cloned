# AURA AI Chat demo video

This renderer produces a 1920 x 1080, 60 fps product demo while keeping the
device screen aligned with the actual 368 x 448 LVGL implementation in
`esp32s3_amoled/main/app/ai_app.c`.

## Render on this workstation

```powershell
$node = "C:\Users\Phong\.cache\codex-runtimes\codex-primary-runtime\dependencies\node\bin\node.exe"
$env:CODEX_NODE_MODULES = "C:\Users\Phong\.cache\codex-runtimes\codex-primary-runtime\dependencies\node\node_modules"
& $node .\render.js
& $node .\verify.js
```

Outputs are written to `output/`:

- `aura_ai_chat_demo.mp4`
- `aura_ai_chat_demo_poster.png`

Microsoft Edge performs the local H.264 encoding through `MediaRecorder`; an
FFmpeg installation is not required.

## Edit the sequence

The complete deterministic timeline is in `index.html`:

- `DURATION_MS` changes total duration.
- `responseAt(time)` controls the streamed chunks.
- `stateAt(time)` controls Ready/Sending/Thinking/Streaming.
- The user message is `Who are you?`.
- The response is `I am AURA, your AI-powered assistant.`.

The thinking dots advance every 320 ms, matching the firmware. Bubble entrance
motion matches the firmware patch: opacity 180 ms, translation 220 ms, and zoom
240 ms.

## Fidelity boundary

The UI geometry, palette, typography sizes, state sequence, dots, and bubble
motion match the firmware. The surrounding floating product shell, lighting,
marketing copy, and camera-like reveal are presentation-only visual treatment.

Montserrat is bundled under the SIL Open Font License in `assets/OFL.txt`.
