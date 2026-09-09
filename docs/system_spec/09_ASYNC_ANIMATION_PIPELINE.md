# Asynchronous Animation Pipeline

## Scope

This specification freezes the implemented assistive-core playback contract. It
does not alter TinyML class labels, model bytes, tensor dimensions, or the
inference task. The active AI service still allocates its configured tensor
arena in PSRAM and runs on Core 1.

## Runtime Pipeline

```text
Core 0                         Core 1
SD reader, priority 5          LVGL task, priority 2
  CLIP.AUR open/read              5 ms animation timer
       | raw queue                 | RGB ready queue, no wait
JPEG decoder, priority 4          lv_img source binding
  3 RGB565 PSRAM slots             | internal DMA draw buffers
       |                           v
       +-----------------------> SH8601 QSPI DMA
```

The reader owns one persistent clip handle and the SD storage mutex. The
decoder opens the `esp_new_jpeg` handle for a frame, decodes it, and closes it
before releasing the compressed slot; this returns the decoder's internal DMA
allocations to the heap so the SDMMC reader can continue allocating its own
DMA resources. The decoder writes only an RGB slot received from `rgb_free`.
LVGL owns a decoded slot only after receiving its descriptor. A displayed slot
is returned only after its image reference is detached or replaced. Cancellation
does not permit a worker to abandon an acquired slot.

An atomic generation counter invalidates frames from Skip, Close, Replay, and
replacement sequences. Natural clip transitions keep the same generation and
preserve read-ahead. Each frame/error also carries its sequence clip index.
Future-clip errors are retained without cutting short earlier clips. Startup
workers remain behind a notification gate until every resource is initialized;
failed initialization rolls back tasks, queues, and buffers.

## Two-Pass Playback

Each queued clip plays twice total: `A, A, B, B`. There are two passes, not an
initial pass plus two repeats. Skip abandons the remaining passes and moves to
the next distinct clip entry. Replay restarts the whole sequence. Close cancels.

The request holds up to 24 clip names. The worker emits logical frame indices
`0..2*frame_count-1`, mapped to stored frames by modulo. It reads across the
repeat boundary and opens the next clip when the bounded raw buffers permit.
No JPEG duplication on SD or whole-clip decoded cache is required.

Initial playback prefills up to three decoded frames. Natural transitions keep
the previous final frame owned and visible while prefilling up to two frames
of the next clip. Rebuffering likewise retains the displayed slot and waits
for up to two future frames, capped by the remaining frame count. This avoids
waiting for three free slots while the UI retains one of the three buffers.

## Memory Contract

The pipeline allocates aligned buffers once:

| Pool | Count | Bytes each | Total |
|---|---:|---:|---:|
| Compressed JPEG PSRAM buffers | 2 | 65,536 | 131,072 |
| RGB565 PSRAM buffers | 3 | 140,800 | 422,400 |
| SD read staging buffer, internal DMA | 1 | 512 | 512 |

RGB565 geometry is exactly `320 x 220`, row-major, two bytes per pixel. The
decoder is configured for `JPEG_PIXEL_FORMAT_RGB565_BE`, matching the current
LVGL 16-bit byte order. The `esp_new_jpeg` decoder owns its bounded internal
context; the application does not pass a caller-owned JPEG work buffer. The
512-byte staging buffer is allocated with
`MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA` and is used to avoid SDMMC bounce-buffer
allocation for PSRAM destinations. The application currently passes a
4,096,000-byte TinyML tensor-arena request from `app_main.cpp`; the animation
pool is additional PSRAM consumption.

## CLIP.AUR Version 1

All integer fields are little-endian. The header is exactly 16 bytes:

| Offset | Size | Field | Value/meaning |
|---:|---:|---|---|
| 0 | 4 | magic | ASCII `AURA` |
| 4 | 1 | version | `1` |
| 5 | 1 | codec | `1`, baseline JPEG |
| 6 | 2 | width | `320` |
| 8 | 2 | height | `220` |
| 10 | 2 | frame_count | `1..999` |
| 12 | 2 | fps_num | nonzero |
| 14 | 2 | fps_den | nonzero |

The index begins at offset 16 and has `frame_count` entries. Each entry is
exactly `<uint32 offset, uint32 length>` and is packed with `struct.pack("<II")`.
The first payload offset is `align4(16 + frame_count * 8)`. Each following
payload begins at `align4(previous_offset + previous_length)`. Padding is zero.
The current firmware requires the final aligned payload end to equal the file
size and rejects overlaps, gaps other than alignment padding, oversized frames,
unknown codecs, and invalid geometry. Total container size is limited to
2,097,152 bytes. JPEG entries are limited to 65,536 bytes; the host packer's
default asset profile is the stricter 16,384 bytes. Rates must be between 0.5
and 50 FPS with nonzero uint16 numerator/denominator. Payload padding is
checked for zero as each frame is read, before publishing that frame.

## Timing

The container stores rational FPS instead of relying on rounded milliseconds.
Frame `i` has an intended presentation timestamp:

```text
PTS_us(i) = floor(i * 1,000,000 * fps_den / fps_num)
```

The rational PTS difference determines each frame's intended hold interval. The
LVGL task uses `esp_timer_get_time()`. When the first frame's complete software
refresh finishes, it establishes the clip epoch. For logical frame `i`, the
next deadline is `epoch_us + PTS_us(i + 1)`. Image DRAW_POST only records that
the frame participated in a render; the display monitor callback updates the
deadline after the entire software refresh completes. Partial-render strips
must not individually start that deadline. Unrelated redraws do not reset it.

There is no overdue-frame catch-up. An underrun repeats the displayed frame,
refills the future-frame watermark, and gives the next rendered frame its full
hold interval. Final frames in both passes follow the same rule. Render and
polling overhead can extend the clip duration. This is deliberate readable
playback rather than a guarantee of exact wall-clock FPS. The final frame of
the final queued clip receives an additional 700,000 us hold before completion.
The monitor callback is not a physical panel scanout/TE fence; the final DMA
chunk may still be in flight. The UI task does not read SD or decode JPEG data,
but the conventional LVGL flush path still yields while waiting for DMA.

Legacy `CLIP.TXT` plus `Fxxx.JPG` clips remain readable, but only the container
path removes per-frame `fopen`/`fclose` overhead. New packs should be generated
with `tools/signavatars_pipeline/pack_clips.py` and uploaded with
`tools/signavatars_pipeline/upload_jpeg_pack.py`.

## Host Generation

`render_signavatars_pack.py` accepts `--playback-fps 10`, `20`, `24`, or `25`, writes
`FPS_NUM`/`FPS_DEN` manifest fields, and defaults to 20 FPS for initial device
qualification. `prepare_how2sign_daily.py` records the source duration and
whether its rate is the inferred uniform pose-row rate; it does not claim that
pose-count divided by alignment duration is a measured camera FPS.

Repacking existing JPEGs preserves their rate by default. A rate change through
`pack_clips.py --fps` requires `--allow-retime`: it changes speed, not motion
detail. Regenerate from source motion for more temporal samples. Validation
actually decodes JPEGs, checks baseline 4:2:0, and compares container hashes,
sizes and rational timing against the index. Source/output overlap is rejected
before cleanup. The uploader accepts containers, not loose JPEG replacement
that an existing on-card container could silently override.

The renderer now resamples the source `[T,182]` SMPL-X sequence before mesh
generation. Root, body, left-hand, right-hand, and jaw axis-angle rotations
use quaternion SLERP with hemisphere correction. Expressions and camera
translation use linear interpolation; the local fixed-camera renderer ignores
camera translation. The ten betas shape coefficients are held at the first
pose to prevent fitted-shape flicker. Hand interpolation includes the SMPL-X
model's non-flat hand pose mean before SLERP and subtracts it afterward. This
increases temporal samples without
linearly blending already-rendered vertices. It cannot repair incorrect
dataset annotations or make a dataset-derived sign linguistically authoritative.

The renderer requires the SMPL-X host dependencies (`torch`, `smplx`,
`pyrender`, `trimesh`, and Pillow) to regenerate assets. If those dependencies
are unavailable, firmware changes alone cannot create missing motion frames.

## Storage And Uploads

The statically allocated mutex is published under a cross-core critical
section. Public acquisition is nonblocking and reports EBUSY. The reader
retries only busy opens with 20 ms sleeps for up to approximately five seconds,
checking cancellation between attempts. An active read is not forcibly aborted.
Private unlocked helpers allow legacy manifest selection and opening to remain
one transaction without recursively acquiring the mutex.

Uploads have a five-second input inactivity timeout, nonblocking console input,
and CRLF normalization. They flush/sync the temporary file before installation.
Replacement uses separate `CLIPAUR.BAK` and `CLIPTXT.BAK` backups; failed
installation attempts restore the previous destination and preserve recovery
files. This is recoverable replacement, not a claim of power-loss atomicity.
Console operations report busy rather than waiting behind an entire clip.

## Verification

Host regression command, from the repository root:

```powershell
python -B -m unittest discover -s tools/signavatars_pipeline -v
```

On-device acceptance still requires repeated Skip/Close/Replay, cancellation
while queues are full, allocation-failure injection, removal of the SD card,
interrupted uploads and simultaneous inference/audio. For `animate hello thanks`,
expected pass logs are `D001 1/2`, `D001 2/2`, `D003 1/2`, `D003 2/2`.
The firmware uses Espressif `esp_new_jpeg` (resolved from the
`>=0.6.1` dependency constraint) with 16-byte-aligned RGB565 output. On the
qualification board, `D001` at 20 FPS completed with average decode 16 ms,
maximum decode 17 ms, average presentation interval 51 ms, and maximum
presentation interval 72 ms in the captured run. `ABOUT` on the card was a
legacy 10 FPS loose-frame clip and completed with average decode 16 ms and
average presentation interval 100 ms; it must be regenerated/repacked at
20-25 FPS to qualify that rate.

Increasing animation frame rate does not add TinyML inference classes. New
inference gestures still require retraining/replacing the embedded model and
updating its label mapping separately.
