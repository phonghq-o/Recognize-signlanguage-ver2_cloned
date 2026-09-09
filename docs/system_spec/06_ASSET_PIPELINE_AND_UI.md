# Asset Pipeline & UI Specification

> **Source files analysed:** `tools/render_aura_blender.py`, `tools/generate_sd_animation_pack.py`, `tools/signavatars_pipeline/pipeline_common.py`, `tools/signavatars_pipeline/render_signavatars_pack.py`, `tools/signavatars_pipeline/prepare_how2sign_daily.py`, `tools/signavatars_pipeline/export_mp4_pack.py`, `tools/signavatars_pipeline/selected_words.json`, `tools/build_aura_lowpoly_model.py`, `tools/build_aura_presentation_model.py`, `tools/extract_wlasl_asl_assets.py`, `esp32s3_amoled/main/app/sign_animation_player.c`, `esp32s3_amoled/main/app/sign_animation_player.h`, `esp32s3_amoled/main/app/ai_app.c`, `esp32s3_amoled/main/services/services_lcd.c`, `ANTIGRAVITY_HANDOFF.md`

---

## 1. 3D SignAvatars Research & Datasets

### 1.1 SMPL-X Full-Body Mesh Parameters

The SignAvatars repository uses the **SMPL-X** (Skinned Multi-Person Linear Model with eXpressive details) parametric body model. Each motion annotation is stored as a Python pickle containing a `smplx` key whose value is a NumPy array of shape `[T, 182]` where `T` is the number of frames.

**182-Dimensional Pose Vector Layout** (`render_signavatars_pack.py:motion_to_meshes()`):

| Slice | Dimensions | Description |
|---|---|---|
| `pose[:, 0:3]` | 3 | Global body orientation (rotation vector) |
| `pose[:, 3:66]` | 63 | Body pose: 21 joints × 3 axis-angle components |
| `pose[:, 66:111]` | 45 | Left hand pose (MANO-style PCA coefficients) |
| `pose[:, 111:156]` | 45 | Right hand pose (MANO-style PCA coefficients) |
| `pose[:, 156:159]` | 3 | Jaw pose (facial expression) |
| `pose[:, 159:169]` | 10 | Shape coefficients (betas, body proportions) |
| `pose[:, 169:179]` | 10 | Expression coefficients (facial shape) |
| *(remaining)* | 3 | Unused / padding |

When passed to the SMPL-X model, the jaw and expression slices are **scaled down by 0.35** (`FACE_MOTION_SCALE`) before forwarding, because WLASL fitting sometimes exaggerates mouth opening. The result of a forward pass is a vertex array and a joints array.

**Model loading** (`render_signavatars_pack.py:make_model()`):
```python
smplx.create(
    str(model_root), model_type="smplx", gender="neutral", ext="npz",
    use_pca=False, use_face_contour=True,
    num_betas=10, num_expression_coeffs=10,
    create_global_orient=False, create_body_pose=False,
    create_left_hand_pose=False, create_right_hand_pose=False,
    create_jaw_pose=False, create_leye_pose=False, create_reye_pose=False,
    create_betas=False, create_expression=False, create_transl=False,
)
```

### 1.2 MANO Hand Mesh

Each hand's vertex set is isolated using a lookup table at `common/utils/human_model_files/smplx/MANO_SMPLX_vertex_ids.pkl`, which maps vertex indices to the left and right hand regions. Skin vertices (for shading) are identified by combining:
- MANO hand vertex IDs
- FLAME face-vertex IDs (from `SMPL-X__FLAME_vertex_ids.npy`)
- Template-based head/neck cap: vertices with `v_template[:, 1] < -0.68`

The `pipeline_common.py` `CompatibleUnpickler` handles CUDA tensor storage remapping (`numpy._core` → `numpy.core`) for compatibility with older annotation pickles.

### 1.3 Integration with Public Sign Language Corpuses

| Corpus | Format | Integration Point | Output |
|---|---|---|---|
| **WLASL** (Word-Level ASL Video Dataset) | Per-word pickle annotations (`word2motion/annotations/wlasl_pkls_cropFalse_default_shape/`), `WLASL_v0.3.json` gloss manifest | `render_signavatars_pack.py`, `selected_words.json` | `signavatars_sd_pack/ASL/<CLIP>/F*.JPG` JPEG frames + manifest |
| **How2Sign** (sentence-level, daily conversation) | ZIP archive of per-sentence `.pkl` files, realigned CSV metadata (`how2sign_realigned_*.csv`) | `prepare_how2sign_daily.py` | Three code-generation outputs: `generated_daily_animation_aliases.inc` (firmware), `generated_daily_animation_tokens.py` (backend), `SOURCE_INDEX.csv` (provenance) |
| **HamNoSys** | Referenced in dataset documentation; not directly consumed by the current pipeline | — | — |
| **Phoenix** | Not directly consumed by the current pipeline | — | — |

**How2Sign selection logic** (`prepare_how2sign_daily.py:choose_candidate()`):
1. Normalise each `TARGETS` phrase and match against the realigned CSV `SENTENCE` column
2. Accept candidates with duration in `[0.45, 7.0]` seconds and valid SMPL-X shape `[T, 182]` with `T ≥ 2`
3. Score by: `max(left_valid, right_valid) + 0.30 × min(left_valid, right_valid) − 0.035 × |duration − desired|`
4. Reject if the best hand has `< 50%` visibility (insufficient for avatar rendering)
5. Emit 115 `Target` phrases covering greetings, confirmations, questions, navigation, and social expressions

---

## 2. Automated Blender Headless Toolchain

### 2.1 `render_aura_blender.py` — Presentation Model Pipeline

Runs headlessly in Blender 5.2.0 (portable Windows binary at `tools/blender-portable/`).

**Pipeline stages:**

```
OBJ import (aura_glove_presentation_concept.obj)
       ↓
Scene cleanup: remove primitive capsule mannequin (forearm/palm/finger_/thumb prefixes)
       ↓
Material assignment: palette mapping → Principled BSDF materials
       ↓
Copper wiring replacement: cubic Bézier splines → NURBS poly curves
       ↓
High-resolution anatomical hand: ellipsoid primitives + tapered limbs → voxel union (0.8 mm)
       ↓
Subdivision surface (Catmull-Clark × 2 render levels)
       ↓
Screen UI panels: procedurally placed cubes with bevel modifier
       ↓
Ground plane + studio lighting (3 × Area lights: key softbox, fill softbox, rim)
       ↓
Presentation camera: 76 mm lens, 36 mm sensor, ~35° angle
       ↓
BLENDER_EEVEE render → PNG 1800 × 1200
       ↓
Orthographic top view → PNG (inspect product architecture)
       ↓
Product-only GLB export (Draco level 6, 0.001 scale, no camera/lights)
```

**Material palette** (Principled BSDF, all roughness/metallic values tuned):

| Slot | RGB | Roughness | Metallic | Notes |
|---|---|---|---|---|
| `skin` | (0.48, 0.205, 0.090) | 0.62 | — | Warm skin tone |
| `printed_black` | (0.012, 0.016, 0.021) | 0.36 | — | Case body |
| `fabric_black` | (0.008, 0.011, 0.014) | 0.78 | — | Strap |
| `sensor_black` | (0.025, 0.032, 0.040) | 0.52 | — | Sensor rails |
| `bezel_black` | (0.004, 0.006, 0.009) | 0.20 | — | Coat: 0.55 |
| `screen` | (0.005, 0.018, 0.024) | 0.10 | 0.08 | Coat: 1.0, Emission: (0.0, 0.18, 0.26) |
| `copper` | (0.60, 0.15, 0.035) | 0.28 | 0.72 | Wiring |
| `silver` | (0.48, 0.52, 0.56) | 0.24 | 0.75 | Trim |

**Skin shader** (`skin_material()`): Principled BSDF with subsurface weight 0.055, noise texture (scale 0.21, detail 3.0, roughness 0.58) → Bump node (strength 0.16, distance 0.22) → Normal input.

**GLB export**: Authoring is in millimetres; glTF defines one unit as one metre. A `0.001` world-scale matrix is baked on export then restored, so subsequent Blender editing remains at millimetre scale.

### 2.2 `render_signavatars_pack.py` — Sign Avatar JPEG Pack Pipeline

**Input:** WLASL word annotations (pickle + video_id), `selected_words.json` gloss selection  
**Output:** ESP32-ready FAT 8.3 JPEG pack

```
Pickle annotations (SMPL-X [T,182] per word)
       ↓
SMPL-X model forward pass → vertices [T, V, 3], joints [T, 55, 3]
       ↓
Camera orientation fix: vertices[..., 1:] *= -1.0 (Y-down → Y-up)
       ↓
Avatar rendering (pyrender OffscreenRenderer, 320 × 220 px)
  • Mesh: trimesh with vertex colours (teal clothing, skin tone from skin_ids)
  • Eyes: icosphere markers at joints 23, 24 (deliberate friendly avatar)
  • Camera: OrthographicCamera, xmag=0.83, ymag=0.57 (fixed framing)
  • Lights: key (2.25 intensity) + fill (0.55, 0.9, 1.0 colour)
  • Background: gradient + glow halo + gloss pill badge
       ↓
Source resampling: 25 FPS → 10 FPS (preserve final frame)
       ↓
JPEG output: quality=88, progressive=False, subsampling=4:2:0
       ↓
Manifest per clip: AURA-JPG-1, WORD, CLIP, SOURCE, SIZE, FRAMES, FRAME_MS
       ↓
SD card FAT 8.3 structure: ASL/<CLIP>/CLIP.AUR (indexed container; legacy
CLIP.TXT + F000.JPG … FNNN.JPG remains a migration fallback)
       ↓
INDEX.CSV (master gloss → clip → video_id → frame count → byte size)
       ↓
Contact sheet: 4-column grid PNG for review
```

**Render resolution:** 320 × 220 pixels (FAT 8.3 safe filename, 64 KiB JPEG budget). Subsampling `4:2:0` keeps luminance edges (defining fingers) while reducing SD traffic and the ESP32's chroma IDCT workload. Target ≤ 64 KB per frame (enforced by `MAX_JPEG_BYTES = 64 * 1024`).

### 2.3 `export_mp4_pack.py` — Desktop Preview Reeler

Reads the generated JPEG pack, encodes each clip as a separate MP4 (`mp4v`, 10 FPS, 320 × 220), then concatenates all clips with a 700 ms final-frame hold into `ALL_20_SIGNS.mp4`. Generates `WATCH_AND_COMPARE.html` with side-by-side `<video>` elements linking back to original WLASL source URLs.

---

## 3. Binary Asset Packaging

### 3.1 Ground Truth: Procedural vs. SD Card

> **Critical clarification** (from `ANTIGRAVITY_HANDOFF.md §391`): *"Do not claim the animations are loaded from an SD card. They are procedural keyframes compiled into firmware."*

There are **two animation systems** in `sign_animation_player.c`:

| System | Source | Storage | Format | When used |
|---|---|---|---|---|
| **Firmware procedural** | `sign_animation_player.c` constants | Flash (RO) | C `SignKeyframe` structs, interpolated at 33 ms | Default; plays on every `SIGN_ANIMATION_*` enum ID |
| **SD card skeletal** | `services_sd_animation_assets.h` | SD card (FAT) | Binary struct arrays (`SdSkeletalAnimationAsset`) | When a `skeletal_name` is queued that is not null |
| **SD card JPEG** | `services_sd_animation_assets.h` | SD card (FAT) | JPEG frame sequences | When a `jpeg_name` is queued; decoded to RGB565 in real time |

The `generate_sd_animation_pack.py` tool produces **text `.ani` files** (prototype demo motions), not binary SD card assets. The actual SD card binary decoder consumes the C header `services_sd_animation_assets.h` which embeds the pre-parsed skeletal and JPEG metadata.

**Three-slot priority** per `SignQueueEntry`:
```c
typedef struct {
    const SignAnimation *fallback;     // firmware procedural (always valid)
    char skeletal_name[SD_ANIMATION_NAME_MAX];  // "" = unused
    char jpeg_name[SD_JPEG_CLIP_NAME_MAX];     // "" = unused
    char display_word[SD_JPEG_WORD_MAX];
} SignQueueEntry;
```

If the firmware cannot open the SD card, it silently falls back to procedural animations. The SD card slot system allows any animation token to use whichever source provides the highest-quality asset.

### 3.2 Firmware Procedural Animation Format

Each procedural animation is a `const SignKeyframe[]` array plus a `const SignAnimation` descriptor:

```c
typedef struct {
    int16_t left_elbow_x, left_elbow_y;
    int16_t left_hand_x, left_hand_y;
    int16_t right_elbow_x, right_elbow_y;
    int16_t right_hand_x, right_hand_y;
    HandShape left_shape;   // enum: OPEN=0, FIST=1, PINCH=2, FLAT=3, INDEX=4, THUMBS_UP=5
    HandShape right_shape;
} AvatarPose;

typedef struct {
    AvatarPose pose;
    uint16_t duration_ms;
} SignKeyframe;
```

The `FRAME(...)` macro builds a `SignKeyframe` with the specified duration in milliseconds as the first argument, followed by the 11 pose fields. The `NEUTRAL` baseline hand pose is `(126, 142, 132, 184, 194, 142, 188, 184, 0, 0)` — a mid-position open hand at both elbows.

**Embedded animations** (14 concepts, `SIGN_ANIMATION_COUNT = 14`): HELLO, YES, NO, HELP, THANKS, PLEASE, SORRY, STOP, MORE, ME, YOU, WANT, NEED, EAT.

Each has 4–6 frames at 220–300 ms per frame, totalling roughly 1.5–2.0 seconds of playback.

**Alias table** (`SignAlias ALIASES[]`): 27 lowercase word aliases map to the 14 named animation IDs (e.g., `"hi"` → `HELLO`, `"yeah"` → `YES`, `"food"` → `EAT`).

### 3.3 SD Card JPEG Manifest Format

Generated by `render_signavatars_pack.py` into each clip folder as `CLIP.TXT`:

```
AURA-JPG-1
WORD <gloss>
CLIP <8-char-id>
SOURCE WLASL:<video_id>
SIZE <width> <height>
FRAMES <count>
FRAME_MS <ms-per-frame>
```

For the How2Sign daily vocabulary, the `prepare_how2sign_daily.py` script generates a separate firmware include (`generated_daily_animation_aliases.inc`) with C struct initialisers mapping lowercase tokens to clip IDs (e.g., `{how_are_you, "D001"}`).

---

## 4. AMOLED UI State Machine

### 4.1 Screen Hierarchy

```
Boot / Splash  (ESP-IDF logo, brief)
     ↓
Home Screen  (s_home_screen)
  └── AI icon button → AI Screen
     ↓
AI Conversation Screen  (s_ai_screen)
  ├── Header: battery label, time label, Wi-Fi label
  ├── Mode Bar: [Sign] [Listen] [Assist]
  │
  ├── ── CONVERSATION_MODE_SIGN ──
  │     └── Message list + Composer + Record button
  │         State: READY → SIGNING → FINISHING → ANIMATING → READY
  │
  ├── ── CONVERSATION_MODE_LISTEN ──
  │     └── Listen panel (transcript, display, level bar)
  │         State: READY → RECORDING → UPLOADING → TRANSCRIBING → ANIMATING → READY
  │
  └── ── CONVERSATION_MODE_ASSISTANT ── (dormant, no current UI entry)
```

**Display configuration** (`services_lcd.c`):
- Panel: SH8601 AMOLED, 368 × 448 pixels
- LVGL colour depth: 16-bit (RGB565)
- DMA buffer height: 56 rows (8× down from 112, leaving enough internal RAM for Wi-Fi driver)
- LVGL tick period: 2 ms
- SPI host: SPI2 (`LCD_HOST = SPI2_HOST`)
- Touch: FT5x06 via I2C0 (SDA GPIO 15, SCL GPIO 14)

### 4.2 Chat UI State Machine

`ChatUiState` enum in `ai_app.c`:

| State | Status text | Record button | Notes |
|---|---|---|---|
| `CHAT_UI_READY` | "Ready" | Green, "Hold to listen" | Idle; awaiting input |
| `CHAT_UI_SIGNING` | "Signing" | — | Gesture being classified |
| `CHAT_UI_FINISHING` | "Finishing..." | — | Utterance endpoint detected |
| `CHAT_UI_SENDING` | "Sending" | — | Chat turn in flight |
| `CHAT_UI_THINKING` | "Thinking" | — | Provider processing |
| `CHAT_UI_STREAMING` | "Streaming" | — | NDJSON deltas arriving |
| `CHAT_UI_RECORDING` | "Listening" | Red, "Release to send" | Pushbutton held, microphone active |
| `CHAT_UI_UPLOADING` | "Sending audio" | — | PCM batch upload in progress |
| `CHAT_UI_TRANSCRIBING` | "Transcribing" | — | Waiting for Gemini response |
| `CHAT_UI_ANIMATING` | "Animating" | — | Avatar animation playing |
| `CHAT_UI_OFFLINE` | "Offline" (red) | — | No Wi-Fi; network error |
| `CHAT_UI_ERROR` | "Error" (red) | — | Any error from services |

`ConversationMode` enum (top-level mode selector):

| Mode | Tab label | Wi-Fi label | Behaviour |
|---|---|---|---|
| `CONVERSATION_MODE_SIGN` | "Sign" | "Local" (green) | Local TinyML gesture → text → PCM speech |
| `CONVERSATION_MODE_LISTEN` | "Listen" | "Wi-Fi..." (grey) | Mic record → upload → Gemini → transcript + animation |
| `CONVERSATION_MODE_ASSISTANT` | "Assist" | "Wi-Fi..." (grey) | Exists but has no current entry point; dormant |

### 4.3 Transition Triggers

```
Pushbutton (GPIO interrupt on BT_USER)
    │
    ├── Release while CONVERSATION_MODE_SIGN:
    │       → gesture classifier triggered
    │       → stability window passed
    │       → CHAT_UI_SIGNING → CHAT_UI_FINISHING → CHAT_UI_ANIMATING
    │       → animation_finished_cb() → CHAT_UI_READY
    │
    └── Hold while CONVERSATION_MODE_LISTEN:
            → CHAT_UI_RECORDING (button turns red)
            → Release:
                → CHAT_UI_UPLOADING
                → CHAT_UI_TRANSCRIBING
                → CHAT_UI_ANIMATING
                → animation_finished_cb() → CHAT_UI_READY

Mode tab click (LVGL LV_EVENT_CLICKED on s_sign_tab / s_listen_tab):
    → set_conversation_mode(CONVERSATION_MODE_SIGN | CONVERSATION_MODE_LISTEN)
    → set_state(CHAT_UI_READY)

Wi-Fi connection event (services_wifi.cpp):
    → Wi-Fi label updates: "Local" (SIGN) or "Wi-Fi: <ssid>" (LISTEN)
    → If connection lost in LISTEN mode → CHAT_UI_OFFLINE

Error from any service:
    → set_state(CHAT_UI_ERROR)
    → Stop/Retry button visible (state == CHAT_UI_ERROR || state == CHAT_UI_OFFLINE)

Network timeout:
    → set_state(CHAT_UI_OFFLINE)
```

### 4.4 Avatar Animation Player Architecture

`sign_animation_player.c` manages three independent playback channels and a shared queue:

**Queue** (`SignQueueEntry s_queue[SIGN_QUEUE_CAPACITY]`): Up to 24 queued animation IDs. Entries resolve aliases at queue time. The SD card `SignQueueEntry` is checked in priority order: `jpeg_name` → `skeletal_name` → `fallback` (firmware procedural).

**Procedural mode** (firmware keyframes): `s_timer` fires every `SIGN_TIMER_PERIOD_MS = 33` ms. Linear interpolation between consecutive `AvatarPose` values using `interpolate_i16(amount_256)` (256-level fixed-point). LVGL line objects draw arms (3-point polyline: shoulder anchor → elbow → hand). LVGL rectangle objects draw palm, thumb, and 3 fingers per hand.

**Skeletal mode** (SD card binary): `s_skeletal_asset` loaded lazily from PSRAM (internal DRAM allocation avoided). `apply_skeletal_frame()` renders hands using pre-computed finger chain indices: `{0, 1, 2, 3, 4}` per finger, 21 points per hand. Arms rendered as 3-point polylines. Firmware hand shape enums (HAND_OPEN, etc.) are **not** used in skeletal mode — the skeletal format encodes hand shape implicitly in the finger positions.

**JPEG mode** (SD card frames): two 64 KiB compressed PSRAM slots, three
320 × 220 × 2-byte RGB565 PSRAM slots, and one 512-byte internal DMA staging
buffer are allocated by the asynchronous pipeline. `esp_new_jpeg` converts a
baseline JPEG to `JPEG_PIXEL_FORMAT_RGB565_BE` through its handle API; output
buffers are 64-byte aligned, satisfying the ESP32-S3 16-byte decoder
requirement. `lv_img_dsc_t` descriptors bind completed RGB565 slots to LVGL;
SD reads and decoding never execute on the LVGL task.

---

## 5. Build Artefacts & Output Paths

| Script | Input | Output directory |
|---|---|---|
| `render_aura_blender.py` | `output/3d/aura_glove_presentation_concept.obj` | `output/3d/` (BLEND, GLB, PNG) |
| `render_signavatars_pack.py` | WLASL pkl annotations | `esp32s3_amoled/output/signavatars_sd_pack/` |
| `prepare_how2sign_daily.py` | `how2sign_pkls_default_shape.zip` | `output/how2sign_daily_prepared/` + firmware + backend |
| `generate_sd_animation_pack.py` | — (procedural) | `demo/sd_animation_pack/*.ani` |
| `export_mp4_pack.py` | `signavatars_sd_pack/` | `output/signavatars_mp4_pack/` |

---

*Last updated from source: `tools/render_aura_blender.py`, `tools/generate_sd_animation_pack.py`, `tools/signavatars_pipeline/pipeline_common.py`, `tools/signavatars_pipeline/render_signavatars_pack.py`, `tools/signavatars_pipeline/prepare_how2sign_daily.py`, `tools/signavatars_pipeline/export_mp4_pack.py`, `esp32s3_amoled/main/app/sign_animation_player.c`, `esp32s3_amoled/main/app/ai_app.c`, `esp32s3_amoled/main/services/services_lcd.c`, `ANTIGRAVITY_HANDOFF.md §391`.*
