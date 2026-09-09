# TinyML Inference Pipeline & Quantization-Aware Training Specification

> **Source files analysed:** `services_ai.cpp`, `services/ai_model/prepare_data.{c,h}`, `app/ai_app.c`, `C_LSTM_QAT_*.ipynb` (8 notebooks, all unit variants), `compare_model.ipynb`, `dummy_data.h`, `model_qat_*.tflite` (model files, sizes confirmed)
>
> **Deployed model:** `aura_model_qat.tflite` — CNN-32LSTM variant (`model_qat_32.tflite`, 86 800 bytes). The CMake `EMBED_FILES` directive embeds this file into the firmware binary at link time. The 96-unit variant is noted as the best accuracy/compression trade-off in the comparison notebook.

---

## 1. Input Feature Contract

### 1.1 Tensor Dimensions

The model accepts a **4-D tensor** shaped `[1, 50, 11, 1]`:

| Dimension | Value | Meaning |
|---|---|---|
| Batch | 1 | Single inference per call |
| Height (temporal) | 50 | 50 consecutive timesteps |
| Width (features) | 11 | 11 sensor channels per timestep |
| Channels | 1 | Single-channel input (no multi-channel conv) |

This 4-D tensor is the Keras/TensorFlow convention for Conv2D layers. The height axis is temporal (frames 0 → 49), and the width axis is the per-frame feature vector.

**Mathematical reshape relationship:** `input[1][h][w][c]` is equivalent to a flat array of 550 float32 values: index `h * 11 + w` for channel 0. The channel dimension is always 0 (single channel, value = the raw feature float).

### 1.2 Feature Ordering (Width Axis, Index 0–10)

The 11-element feature vector per timestep is assembled in `prepare_data.c:push_sample()` and copied into the model input in `services_ai.cpp:run_inference_once()`:

```
Index  Feature         Source / Units           Range observed in dummy_data.h
─────  ─────────────  ──────────────────────  ──────────────────────────────
   0   ax             IMU accelerometer X       −8.2 … +10.8   (×10 scale → ±160 m/s²)
   1   ay             IMU accelerometer Y       "
   2   az             IMU accelerometer Z       "
   3   gx             IMU gyroscope X          −200 … +220  °/s  (±1024 FS)
   4   gy             IMU gyroscope Y            "
   5   gz             IMU gyroscope Z            "
   6   flex[0]       Index finger               0 … 100   (normalised %)
   7   flex[1]       Middle finger              "
   8   flex[2]       Ring finger                "
   9   flex[3]       Little finger              "
  10   flex[4]       Thumb                      "
```

**IMU scaling — the ×10 factor:** The QMI8658 driver (`drivers_qmi8658.cpp`) outputs raw 16-bit ADC values. The firmware converts them to g and °/s, then scales the accelerometer by ×10:

```c
// drivers_qmi8658.cpp (SensorQMI8658.hpp)
x = raw[0] * accelScales;   // accelScales = 16.0 / 32768.0 → raw → g
out->ax = s_acc.x * 10.0f;  // ×10 applied to g, NOT to raw ADC → g × 10
```

```
accelerometer (g)     = raw_adc × 16 / 32768      (full-scale ±16g)
accelerometer (g×10) = accel_g × 10              (scaled output: ≈ ±16)
gyroscope (°/s)      = raw_adc × 1024 / 32768    (full-scale ±1024 °/s)
```

> **Note:** The ×10 multiplier is applied to the accelerometer value **after** the g conversion (16.0 / 32768.0), not to the raw ADC. The resulting output is in "g × 10" units — not m/s². The model was trained on data in this exact scale, so the firmware does not apply a 9.81 m/s² conversion.

The driver then multiplies accelerometer values by **×10** before storing them in the window (visible in the 10× larger magnitudes in `dummy_data.h`: ax≈1.891 vs. the ~0.19 m/s² physical value). This artificial scaling increases the signal magnitude to match the flex-sensor normalised range (0–100), which benefits the CNN feature extraction.

**Flex normalisation:** `services_flexsensor.cpp` computes `norm = ((raw − min) / (max − min)) × 100` for each of the 5 sensors. The min/max range is persisted in NVS after factory calibration.

### 1.3 Temporal Window Parameters

| Parameter | Value | Derivation |
|---|---|---|
| Sensor poll rate | 33 ms (30.3 Hz) | `imu_service_task` + `flex_uart_tx` both use 33 ms `vTaskDelayUntil` |
| Inference interval | 20 ms | `ai_service_task` calls `run_inference_once()` every 20 ms |
| Window step (stride) | **10 samples** | `PREPARE_DATA_WINDOW_STEP = 10` |
| Effective overlap | 40 samples (80%) | Window size − step = 50 − 10 |
| Effective inference rate | ~3 Hz | 10 new samples × 33 ms = 330 ms per inference |
| Total window duration | **1 650 ms** | 50 frames × 33 ms/frame |
| Window buffer | 50 × 11 float = 2 200 bytes | Module-static `.bss` array in `prepare_data.c`, not heap-allocated |

The window is a **circular ring buffer** with write index `s_write_index` modulo `PREPARE_DATA_FRAME_COUNT = 50`. After `prepare_data_get_window()` reads the full window, `s_samples_since_window` is reset to 0, blocking the next 10 sensor arrivals before the next inference is permitted. This prevents CPU overload from the mismatch between the 20 ms task loop and the 33 ms sensor period.

### 1.4 Mathematical Normalization

**No Z-score or Min-Max normalization is applied in the C firmware.** The sensor values are written directly as float32 into the ring buffer with the scaling described in §1.2. The model was trained on data in the same scale, so the C firmware simply copies raw float values.

In Python training (`load_dataset_from_export()` in the notebooks):

```python
# No explicit normalization step — raw CSV values are used directly
X = np.round(np.array(samples, dtype=np.float32), 3)
# Shape: (N, 50, 11)
```

The only rounding applied is `np.round(..., 3)` — three decimal places of precision, which matches the `%.3f` format of the exported CSV files.

**Key implication:** The model was trained with:
- Accelerometer values in the raw CSV range (≈−8 to +10, i.e., ×10 scaled m/s²)
- Gyroscope values in raw °/s (≈−200 to +220)
- Flex values as CSV integers (0–100, presumably raw ADC counts from the original data collection)

The ×10 IMU scaling in the ESP32 firmware matches the training scale (confirmed by `dummy_data.h` showing the same magnitude range).

---

## 2. Deep Neural Network Architecture — CNN-LSTM

### 2.1 Architecture Diagram

```
INPUT LAYER
(1, 50, 11, 1)    ← 4-D tensor [batch=1, timesteps=50, features=11, channels=1]
         │
         ▼
┌──────────────────────────────────────────────────────────────────────┐
│  Conv2D #1                                                         │
│    filters=16, kernel=(5,1), activation=relu, padding='same'      │
│    Output shape before reshape: (1, 50, 11, 16)                    │
│    Trainable params: 16×(5×1×1+1) = 96                            │
└──────────────────────────────────────────────────────────────────────┘
         │
         ▼
┌──────────────────────────────────────────────────────────────────────┐
│  MaxPooling2D                                                      │
│    pool_size=(2,1) — halves temporal axis only                     │
│    Output shape: (1, 25, 11, 16)                                   │
└──────────────────────────────────────────────────────────────────────┘
         │
         ▼
┌──────────────────────────────────────────────────────────────────────┐
│  Conv2D #2 (BOTTLENECK)                                            │
│    filters=16, kernel=(1,11), activation=relu, padding='valid'    │
│    Output shape: (1, 25, 1, 16)                                    │
│    Trainable params: 16×(1×11×16+1) = 2 816                       │
└──────────────────────────────────────────────────────────────────────┘
         │
         ▼
┌──────────────────────────────────────────────────────────────────────┐
│  Reshape                                                           │
│    (1, 25, 1, 16) → (1, 25, 16)                                   │
│    "Flattens" the width×channels into a single feature dim         │
│    No trainable parameters                                          │
└──────────────────────────────────────────────────────────────────────┘
         │
         ▼
┌──────────────────────────────────────────────────────────────────────┐
│  LSTM                                                              │
│    units=32 (CNN-32LSTM variant), return_sequences=False           │
│    unroll=True (enables TFLite Micro compatibility)                 │
│    dropout=0.1, kernel/recurrent regularizer=l2(1e-4)               │
│    Output shape: (1, 32)  ← last hidden state only                 │
│    Trainable params: 4×(input+recurrent+bias)×units               │
│    = 4×(16+32+1)×32 = 6 272                                       │
└──────────────────────────────────────────────────────────────────────┘
         │
         ▼
┌──────────────────────────────────────────────────────────────────────┐
│  Dense #1                                                          │
│    units=32, activation=relu                                        │
│    Trainable params: 32×32 + 32 = 1 056                            │
└──────────────────────────────────────────────────────────────────────┘
         │
         ▼
┌──────────────────────────────────────────────────────────────────────┐
│  OUTPUT (Dense #2)                                                 │
│    units=10, activation=softmax                                      │
│    Trainable params: 10×32 + 10 = 330                              │
│    Output shape: (1, 10) — probability distribution over 10 classes │
└──────────────────────────────────────────────────────────────────────┘
```

### 2.2 Layer-by-Layer Parameter Table (CNN-32LSTM — deployed model)

| # | Layer | Output Shape | Kernel / Config | Params | Activation |
|---|---|---|---|---|---|
| 1 | Input | (1, 50, 11, 1) | — | 0 | — |
| 2 | Conv2D #1 | (1, 50, 11, 16) | (5, 1), same | 96 | ReLU |
| 3 | MaxPooling2D | (1, 25, 11, 16) | (2, 1) | 0 | — |
| 4 | Conv2D #2 (bottleneck) | (1, 25, 1, 16) | (1, 11), valid | 2 816 | ReLU |
| 5 | Reshape | (1, 25, 16) | — | 0 | — |
| 6 | LSTM | (1, 32) | unroll=True, dropout=0.1 | 6 272 | — |
| 7 | Dense #1 | (1, 32) | — | 1 056 | ReLU |
| 8 | Dense #2 (output) | (1, 10) | — | 330 | Softmax |
| | **Total** | | | **10 570** | |

### 2.3 Variant Comparison (All Unit Sizes)

| Model Variant | LSTM Units | Dense Units | Base Params | QAT Acc | QAT Size | Compression |
|---|---|---|---|---|---|---|
| CNN-8LSTM | 8 | 8 | 91.7 KB | 77.82% | 79.3 KB | 1.2× |
| CNN-16LSTM | 16 | 16 | 97.9 KB | 95.16% | 80.0 KB | 1.2× |
| **CNN-32LSTM** | **32** | **32** | **117.9 KB** | **97.98%** | **84.8 KB** | **1.4×** |
| CNN-64LSTM | 64 | 64 | 187.7 KB | 97.11% | 103.7 KB | 1.8× |
| CNN-96LSTM | 96 | 96 | 294.9 KB | 98.39% | 132.5 KB | 2.2× |
| CNN-128LSTM | 128 | 128 | 447.5 KB | 97.98% | 166.7 KB | 2.7× |

> **Deployment note:** The firmware currently embeds `aura_model_qat.tflite` (CNN-32LSTM, 84.8 KB, 97.98% QAT accuracy). The notebooks and `compare_model.ipynb` identify CNN-96LSTM as the best trade-off (98.39% accuracy, 132.5 KB). Swapping the embedded model requires updating `CMakeLists.txt` and rebuilding.

### 2.4 Complete Gesture Class Mapping

| Class ID | Semantic Label | Role | Trigger in Firmware |
|---|---|---|---|
| **0** | **Free** | **Neutral / Idle** | `prediction.reason = AI_RESULT_NEUTRAL`; `audio_service_play_index()` suppressed in `gesture_ble` |
| 1 | Hold | Active gesture | Normal class |
| 2 | Happy | Active gesture | Normal class |
| 3 | Hello | Active gesture | Normal class |
| 4 | I | Active gesture | Normal class |
| 5 | Meet | Active gesture | Normal class |
| 6 | Name | Active gesture | Normal class |
| 7 | You | Active gesture | Normal class |
| 8 | Thank_you | Active gesture | Normal class |
| 9 | Good_bye | Active gesture | Normal class |

The `s_label_names[]` array in `services_ai.cpp` encodes this mapping. Class 0 is the **only class with special firmware handling** — it is intercepted before reaching the utterance service and marked as `AI_RESULT_NEUTRAL` to prevent word commitment.

---

## 3. Quantization-Aware Training (QAT)

### 3.1 Training Pipeline Overview

The QAT pipeline consists of two phases:

```
Phase 1: Base Model Training (float32)
───────────────────────────────────────────────────────
  Input: (N, 50, 11, 1) raw sensor data
  Architecture: Conv2D(16) → MaxPool2D → Conv2D(16) → Reshape → LSTM → Dense → Dense(10)
  Optimizer: Adam (lr=0.005 for 32-unit, 0.003 for 96/128-unit variants)
  Loss: categorical_crossentropy
  Class weighting: compute_class_weight('balanced') — addresses class imbalance
  Early stopping: patience=30 on val_loss, restore_best_weights
  Result: best_base_model.h5

Phase 2: QAT Fine-Tuning (from scratch, not from base)
───────────────────────────────────────────────────────
  Input: same (N, 50, 11, 1)
  Architecture: same Conv+LSTM structure with QKeras quantizers
  Optimizer: Adam (lr=0.005 for 32-unit; 0.0005 for 96-unit; 0.001 for 128-unit)
  Loss: categorical_crossentropy (same)
  Early stopping: patience=30 on val_loss, restore_best_weights
  TFLite conversion: INT16 activations + INT8 weights
  Result: model_qat_<units>.tflite
```

**Critical finding:** The notebook code **does not transfer weights from the base model** before QAT fine-tuning:
```python
# print("\n--- Transferring weights from Base to QAT Model ---")
# qat_model.set_weights(base_model.get_weights())   # ← COMMENTED OUT
```
The QAT model trains from scratch, which means it learns quantized-representation-friendly weights independently rather than fine-tuning from a converged float32 model.

### 3.2 QKeras Quantizer Configuration

The exact quantizer settings applied to every QAT layer:

```python
# Weight quantization (applied to all Conv2D, Dense, QLSTM kernel/bias)
weight_quantizer = quantized_bits(bits=8,  # 8-bit weights
                                  integer=0,       # symmetric around 0 (no integer offset)
                                  symmetric=1,      # symmetric range
                                  alpha=1)         # clip at [−1, 1] in normalised space

# Recurrent/state quantization (QLSTM recurrent kernel and cell state)
state_quantizer = quantized_bits(bits=16, # 16-bit cell state
                                 integer=0,
                                 symmetric=1,
                                 alpha=1)

# Activation quantization — quantized ReLU
act_16 = 'quantized_relu(16)'   # ReLU with 16-bit output range
                               # Effective range: [0, 2^16 − 1] = [0, 65535]

# Input layer quantizer
QActivation(quantized_bits(bits=16, integer=4, symmetric=1), name='input_int16')
# integer=4 means the fractional part has 16−4=12 bits of precision
# range ≈ [−2^4, 2^4] = [−16, 16]
```

### 3.3 QAT Layer Stack (CNN-32LSTM)

```python
qat_model = Sequential([
    Input(shape=(50, 11, 1)),
    QActivation(quantized_bits(bits=16, integer=4, symmetric=1), name='input_int16'),

    # CNN Block 1
    QConv2D(16, (5,1), padding='same',
             kernel_quantizer=weight_quantizer,
             bias_quantizer=weight_quantizer),
    QActivation(act_16),
    MaxPooling2D(pool_size=(2,1)),

    # CNN Block 2 — bottleneck
    QConv2D(16, kernel_size=(1,11), padding='valid',
             kernel_quantizer=weight_quantizer,
             bias_quantizer=weight_quantizer),
    QActivation(act_16),

    Reshape((25, 16)),

    # LSTM Block
    QLSTM(32,
          return_sequences=False, unroll=True,
          kernel_quantizer=weight_quantizer,
          recurrent_quantizer=weight_quantizer,
          bias_quantizer=weight_quantizer,
          state_quantizer=state_quantizer,
          kernel_regularizer=regularizers.l2(1e-4),
          recurrent_regularizer=regularizers.l2(1e-4)),
    QActivation(act_16),

    # Dense Block
    QDense(32,
           kernel_quantizer=weight_quantizer,
           bias_quantizer=weight_quantizer),
    QActivation(act_16),

    QDense(n_outputs=10,
           kernel_quantizer=weight_quantizer,
           bias_quantizer=weight_quantizer),
    Activation('softmax')
])
```

### 3.4 TFLite Conversion Parameters

```python
converter_qat = tf.lite.TFLiteConverter.from_keras_model(export_model)

# Post-training quantization + QAT weight specialisation
converter_qat.optimizations = [tf.lite.Optimize.DEFAULT]

# Enforce INT16 activation + INT8 weight operators
converter_qat.target_spec.supported_ops = [
    tf.lite.OpsSet.EXPERIMENTAL_TFLITE_BUILTINS_ACTIVATIONS_INT16_WEIGHTS_INT8,
]

# Input/output remain float32 in the converted TFLite file
# (dequantization happens inside the interpreter)
# converter_qat.inference_input_type = tf.float32   # ← default
# converter_qat.inference_output_type = tf.float32 # ← default
```

**`EXPERIMENTAL_TFLITE_BUILTINS_ACTIVATIONS_INT16_WEIGHTS_INT8`** means:
- **Activations**: INT16 (signed, 16-bit) — provides better precision for accumulation during convolutions/LSTMs than INT8
- **Weights**: INT8 (signed, 8-bit) — compressed storage and computation
- The QAT-trained weights are automatically converted from their QKeras 8-bit representation to TFLite INT8 format
- The LSTM cell state uses 16-bit representation (matching `state_quantizer=16`)

### 3.5 Full Training Hyperparameters (CNN-32LSTM variant)

| Parameter | Value | Notes |
|---|---|---|
| Epochs (budget) | 300 | Early stopping (patience=30) typically terminates around 50–100 epochs |
| Batch size | 1 024 | Large batch to smooth gradient for LSTM convergence |
| Loss function | `categorical_crossentropy` | Multi-class log loss |
| Optimizer (base) | Adam, lr=0.005 | |
| Optimizer (QAT) | Adam, lr=0.005 | 32-unit; 0.0005 for 96-unit; 0.001 for 128-unit |
| Early stopping | `patience=30`, `restore_best_weights=True` | Monitor: `val_loss` |
| Class weights | `compute_class_weight('balanced')` | sklearn.utils.class_weight |
| Validation split | 80/20 of remaining after 10% test split | |
| Test split | 10% of total | `train_test_split(..., test_size=0.1, stratify=y)` |
| Regularization | L2(1e-4) on LSTM kernel and recurrent weights | Dropout=0.1 on LSTM |
| Weight initialisation | QKeras default (quantized-aware) | |
| Input augmentation | None | No temporal cropping or jitter |

---

## 4. TFLite Micro Firmware Deployment

### 4.1 Tensor Arena Sizing

| Parameter | Value | Source |
|---|---|---|
| `DEFAULT_TENSOR_ARENA_SIZE` | **4 096 000 bytes (4 MB)** | `services_ai.cpp` constant `DEFAULT_TENSOR_ARENA_SIZE` |
| Deployed allocation | 4 096 000 bytes | `app_main.cpp` passes `tensor_arena_size=4*1024*1024` |
| Placement | PSRAM (preferred), Internal SRAM (fallback) | `esp_psram_is_initialized()` check + `MALLOC_CAP_SPIRAM` |
| Model size (CNN-32LSTM) | 86 800 bytes (84.8 KB) | `model_qat_32.tflite` |
| Arena utilisation | ≈2% | 86.8 KB model within 4 MB arena |

The arena size of **4 MB** is deliberately much larger than the model. TFLite Micro allocates:
1. Model metadata and operator registry (~tens of KB)
2. Intermediate activation tensors for each layer (the Conv2D bottleneck, LSTM cell state, and Dense activations)
3. The LSTM unrolled state — this is the dominant consumer, as `unroll=True` creates 25 individual LSTM step tensors

The CNN-96LSTM model (132.5 KB) would fit within the same 4 MB arena; only the ~500 KB larger models (CNN-128LSTM at 166.7 KB + activation tensors) approach concerning levels.

### 4.2 Model Embedding in Firmware

The model binary blob is embedded at compile/link time via ESP-IDF's `EMBED_FILES` directive in `CMakeLists.txt`:

```cpp
// Firmware references the embedded model as a symbol pair:
extern const uint8_t _binary_aura_model_qat_start[] asm("_binary_aura_model_qat_start");
extern const uint8_t _binary_aura_model_qat_end[]   asm("_binary_aura_model_qat_end");

// Runtime: size is computed from the symbol difference
const size_t model_size = static_cast<size_t>(_binary_aura_model_qat_end - _binary_aura_model_qat_start);
```

This approach stores the model in the **OTA app partition** (flash), not in PSRAM. At boot, the pointer `_binary_aura_model_qat_start` points directly into flash; no RAM is consumed for model storage beyond the arena.

### 4.3 Interpreter Invocation Lifecycle

```
┌─────────────────────────────────────────────────────────────────────────────┐
│  ai_service_start(cfg)                                                       │
│  ┌───────────────────────────────────────────────────────────────────────┐ │
│  │ 1. init_resolver_if_needed()                                          │ │
│  │    Registers 25 TFLite Micro ops into s_resolver:                     │ │
│  │    Conv2D, MaxPool2D, Reshape, Dequantize, Fill, FullyConnected,    │ │
│  │    Logistic, Mul, Pack, Quantize, Shape, Softmax, Split,             │ │
│  │    StridedSlice, Tanh, Transpose, Unpack, Round, Sub, Minimum,         │ │
│  │    Maximum, SelectV2, LessEqual, Relu, Add                           │ │
│  └───────────────────────────────────────────────────────────────────────┘ │
│  ┌───────────────────────────────────────────────────────────────────────┐ │
│  │ 2. allocate_tensor_arena(4 MB, prefer_psram=true)                      │ │
│  │    heap_caps_calloc(1, 4_194_304, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) │ │
│  │    Falls back to MALLOC_CAP_INTERNAL if PSRAM unavailable               │ │
│  └───────────────────────────────────────────────────────────────────────┘ │
│  ┌───────────────────────────────────────────────────────────────────────┐ │
│  │ 3. bind_default_model()                                               │ │
│  │    tflite::GetModel(_binary_aura_model_qat_start) → s_model          │ │
│  │    Schema version check: candidate_model->version() == TFLITE_SCHEMA_VERSION │
│  │    new MicroInterpreter(model, resolver, arena, arena_size) → s_interp  │ │
│  │    s_interpreter->AllocateTensors() → kTfLiteOk                        │ │
│  │    s_input  = s_interpreter->input(0)                                 │ │
│  │    s_output = s_interpreter->output(0)                                 │ │
│  └───────────────────────────────────────────────────────────────────────┘ │
│  ┌───────────────────────────────────────────────────────────────────────┐ │
│  │ 4. xTaskCreatePinnedToCore(ai_task, "ai_service_task", ..., CORE=1)    │ │
│  │    Task starts at tskIDLE_PRIORITY; raises to 1 after model binds      │ │
│  └───────────────────────────────────────────────────────────────────────┘ │
└─────────────────────────────────────────────────────────────────────────────┘

┌─────────────────────────────────────────────────────────────────────────────┐
│  ai_task (infinite loop)                                                   │
│                                                                              │
│  while (true) {                                                             │
│      run_inference_once();                                                   │
│      vTaskDelay(pdMS_TO_TICKS(20));   // 20 ms between inferences          │
│  }                                                                           │
└─────────────────────────────────────────────────────────────────────────────┘

┌─────────────────────────────────────────────────────────────────────────────┐
│  run_inference_once() — called every 20 ms                                 │
│                                                                              │
│  STEP 1: Acquire sensor window                                             │
│  ─────────────────────────────────                                         │
│  prepare_data_get_window(sensor_data, 50×11)                                │
│    Returns false if s_samples_since_window < 10 (blocks first 10 samples)   │
│    On success: copies 50×11 floats into local sensor_data[]                │
│    Resets s_samples_since_window = 0 (blocks next 10 arrivals)              │
│                                                                              │
│  STEP 2: Copy into model input tensor                                      │
│  ──────────────────────────────────────                                    │
│  Input tensor dims verified: [1, 50, 11, 1] (4-D, kTfLiteFloat32)        │
│  for h in 0..49, w in 0..10, c in 0..0:                                  │
│      if h<50 && w<11 && c==0:                                             │
│          s_input->data.f[h*11 + w] = sensor_data[h*11 + w]               │
│      else:                                                                 │
│          s_input->data.f[out_index++] = 0.0f   // zero-pad if mismatch   │
│                                                                              │
│  STEP 3: Invoke model                                                       │
│  ────────────────────                                                      │
│  start_time = esp_timer_get_time()                                        │
│  invoke_status = s_interpreter->Invoke()                                  │
│  end_time = esp_timer_get_time()                                          │
│  infer_us = end_time − start_time   // profiling                          │
│                                                                              │
│  STEP 4: Dequantize output                                                  │
│  ───────────────────────                                                   │
│  // TFLite Micro output tensor is float32 (inference_output_type=float32)  │
│  // Dequantization is implicit — values are already in float32             │
│  y_pred = s_output->data.f   // float32* of length 10                     │
│  predicted_label = argmax_i(y_pred[i])                                    │
│  max_val = max_i(y_pred[i])   // confidence score                          │
│                                                                              │
│  STEP 5: Classify and route                                                │
│  ──────────────────────────                                                │
│  if max_val < 0.98:    reason = AI_RESULT_LOW_CONFIDENCE                 │
│  else if predicted_label == 0:  reason = AI_RESULT_NEUTRAL             │
│  else:                    reason = AI_RESULT_VALID                       │
│                                                                              │
│  AiPrediction pred = { label_id, confidence=max_val, reason, timestamp_ms }│
│                                                                              │
│  STEP 6: Dispatch                                                          │
│  ──────────                                                                │
│  xQueueSend(s_prediction_queue, &pred, 0)   // non-blocking               │
│  // Queue overflow: pop oldest, push newest (circular)                     │
│                                                                              │
│  if !s_chat_mode && reason == AI_RESULT_VALID:                           │
│      audio_service_play_index(label_id)  // gesture_ble: immediate audio   │
│                                                                              │
│  lcd_service_set_ai_inference(run++, label_id, infer_us)                  │
│  // Updates live inference display on LCD                                   │
│                                                                              │
│  STEP 7: Post-inference housekeeping                                        │
│  ─────────────────────────────────────                                     │
│  check_gyro_motion()  // Updates s_is_gyro_moving for activity detection  │
│  ++s_inference_count                                                        │
│  s_last_inference_us = infer_us                                            │
│                                                                              │
│  return true   // → next vTaskDelay(20ms)                                  │
└─────────────────────────────────────────────────────────────────────────────┘
```

### 4.4 TFLite Op Resolver — Complete List

The firmware registers **25 operators** via `tflite::MicroMutableOpResolver<25>`:

| Category | Operators |
|---|---|
| Convolutional | `Conv2D` |
| Pooling | `MaxPool2D` |
| Tensor manipulation | `Reshape`, `Pack`, `Unpack`, `Transpose`, `StridedSlice`, `Reshape`, `Shape`, `Fill` |
| LSTM-specific | *(handled via unrolled ops)* |
| Dense / Linear | `FullyConnected`, `Add`, `Sub`, `Mul` |
| Activation | `Dequantize`, `Quantize`, `Logistic`, `Softmax`, `Tanh`, `Relu` |
| Control flow | `Split`, `SelectV2`, `LessEqual`, `Round`, `Minimum`, `Maximum` |

> Note: The LSTM op itself is not in the resolver because `unroll=True` decomposes the LSTM into individual step operations (Conv2D, MatMul, Add, Tanh, Logistic) that are already covered by the registered ops.

### 4.5 Output Dequantization Path

The TFLite model is configured with `inference_output_type = tf.float32` (the default when not overridden). This means the output tensor of the TFLite Micro interpreter is directly float32:

```cpp
float *y_pred = s_output->data.f;  // No dequantization needed — already float32
int num_classes = (int)(s_output->bytes / sizeof(float));  // = 10
```

The INT16→INT8 quantization is applied **internally** during the TFLite Micro `Invoke()`. The QAT-trained weights are stored as INT8; the QAT-trained activations are computed in INT16; the output softmax is converted back to float32 before the result tensor is written.

---

## 5. Utterance Stabilization & Debouncing Algorithm

The firmware implements a **two-stage stability filter**: raw AI predictions are first classified by the AI service, then stabilized by the utterance service before any word is committed.

### 5.1 Stage 1 — AI Service Classification

```
For each inference result (label_id, max_val):
│
├─ if max_val < 0.98  →  AI_RESULT_LOW_CONFIDENCE
│   "The model is not sure — ignore this prediction"
│
├─ else if label_id == 0  →  AI_RESULT_NEUTRAL
│   "Free/idle gesture — suppress all routing"
│
└─ else  →  AI_RESULT_VALID
    "Valid gesture — enqueue to s_prediction_queue"
```

The `confidence_threshold = 0.98` is the **primary gate** — it is deliberately very high to reduce false positives. The Neutral class (class 0) is a second, independent filter applied on top of the confidence threshold.

### 5.2 Stage 2 — Utterance Service Stabilization

The utterance service (`services_utterance.cpp`) runs a FreeRTOS task `utterance_task` on Core 0 at priority 3. It implements:

```
utterance_task loop:
  ├─ ai_service_receive_prediction(&prediction, timeout=20ms)
  │     └── Non-blocking receive from s_prediction_queue (length=8)
  │
  ├─ xSemaphoreTake(s_state_mutex, portMAX_DELAY)
  │
  ├─ process_prediction_locked(prediction):
  │     │
  │     ├─ if prediction.reason == AI_RESULT_NEUTRAL:
  │     │     s_candidate_label = UINT8_MAX
  │     │     s_candidate_count = 0
  │     │     s_released_since_commit = true
  │     │     return  // Neutral resets the candidate
  │     │
  │     ├─ if prediction.reason != AI_RESULT_VALID:
  │     │     s_candidate_label = UINT8_MAX
  │     │     s_candidate_count = 0
  │     │     return  // Low confidence resets the candidate
  │     │
  │     ├─ post_event(CHAT_UI_EVENT_STATE, CHAT_UI_SIGNING)
  │     │
  │     ├─ if prediction.label_id == s_candidate_label:
  │     │     ++s_candidate_count   // Same label: accumulate stability
  │     │     // (capped at UINT8_MAX to prevent overflow)
  │     │
  │     ├─ else:
  │     │     s_candidate_label = prediction.label_id
  │     │     s_candidate_count = 1   // New label: restart count
  │     │
  │     ├─ if s_candidate_count < stable_prediction_count (default=2):
  │     │     return  // NOT YET STABLE — keep waiting
  │     │
  │     ├─ // STABLE — 2 consecutive identical predictions achieved
  │     ├─ if prediction.label_id == s_last_committed_label
  │     │       && !s_released_since_commit:
  │     │     return  // Duplicate without release — suppress
  │     │
  │     ├─ if s_current.word_count < AURA_MAX_UTTERANCE_WORDS (32):
  │     │     COMMIT WORD:
  │     │     s_current.words[s_current.word_count++] = {
  │     │         .id = prediction.label_id,
  │     │         .confidence = prediction.confidence,
  │     │         .timestamp_ms = prediction.timestamp_ms,
  │     │         .label = ai_service_label_name(label_id)
  │     │     }
  │     │     s_last_committed_label = prediction.label_id
  │     │     s_released_since_commit = false
  │     │     publish_composer_locked()  // Update LCD composer text
  │     │
  │     └─ s_candidate_label = UINT8_MAX  // Reset for next word
  │         s_candidate_count = 0
  │
  ├─ update_endpoint_locked():
  │     │
  │     ├─ if !s_enabled || s_busy || word_count == 0: return
  │     │
  │     ├─ prepare_data_get_activity(&activity)
  │     │     // Checks: gyro_energy ≤ 25 && max_flex_delta ≤ 0.015
  │     │     // If neutral: start endpoint timer
  │     │     // If not neutral: reset endpoint timer
  │     │
  │     ├─ if neutral && elapsed_ms >= endpoint_timeout_ms (1000ms):
  │     │     submit_locked()  // Commit utterance to chat service
  │     │
  │     └─ Progress bar: progress = elapsed_ms × 100 / 1000 (%)
  │
  └─ xSemaphoreGive(s_state_mutex)
```

**Key anti-jitter parameters:**

| Parameter | Firmware Constant | Value | Effect |
|---|---|---|---|
| Stable consecutive count | `DEFAULT_STABLE_COUNT` | **2** | Requires 2 identical predictions before committing |
| Confidence threshold | `DEFAULT_CONFIDENCE_THRESHOLD` | **0.98** | Only commits if model is ≥98% confident |
| Endpoint timeout | `DEFAULT_ENDPOINT_MS` | **1 000 ms** | Waits 1 s of neutral activity before submitting |
| Maximum words | `AURA_MAX_UTTERANCE_WORDS` | **32** | Hard cap on utterance length |

### 5.3 Hysteresis / Anti-Jitter Logic

Three mechanisms prevent jitter:

**1. Candidate reset on class change:** When the model predicts a different label, `s_candidate_count` resets to 1 rather than decaying. This means a single "hiccup" prediction adds 1 to the count but does not prevent the next correct prediction from restarting stability.

**2. Duplicate suppression:** If the same label was just committed without returning to neutral (`!s_released_since_commit`), the next stable prediction of that label is suppressed. The user must return to a neutral state (class 0, detected by `AI_RESULT_NEUTRAL`) before the same word can be committed twice.

**3. Neutral reset clears all state:** Any `AI_RESULT_NEUTRAL` prediction (class 0, regardless of confidence) resets `s_candidate_label` and `s_candidate_count`, preventing a neutral frame from being accidentally counted toward stability.

### 5.4 Submit / Endpoint Lifecycle

```
1. User performs sign gesture
2. AI service emits VALID predictions (label=3, confidence=0.99)
3. Utterance service receives: candidate_count=1 → not yet stable
4. AI service emits second VALID prediction (label=3, confidence=0.99)
5. Utterance service: candidate_count=2 → STABLE → commits "Hello"
6. User releases hand → AI service emits NEUTRAL predictions (label=0)
7. Utterance service: neutral resets candidate_count
8. User performs next sign
9. ... (repeat 2-8 for each word)
10. User completes utterance → neutral for ≥1 000 ms
11. Utterance service: submit_locked() → pushes to s_submission_queue
12. aura_chat task receives AiUtterance → sends to cloud LLM
```

---

## 6. Model Comparison Radar Chart Data

The `compare_model.ipynb` generates a radar chart comparing all variants on four axes. Source data:

| Model | Accuracy (%) | Inference Time (ms) | Model Size (KB) | Parameters |
|---|---|---|---|---|
| CNN-8LSTM | 77.82 | 52 | 79.28 | 3 342 |
| CNN-16LSTM | 95.16 | 55 | 79.97 | 5 482 |
| CNN-32LSTM | **97.98** | **63** | **84.77** | **10 586** |
| CNN-64LSTM | 98.79 | 93 | 103.64 | 28 474 |
| CNN-96LSTM | 98.30 | 132 | 132.55 | 56 602 |
| CNN-128LSTM | 97.98 | 180 | 167.97 | 94 970 |

**Note on inference times:** The column labeled "Inference Time (ms)" in `compare_model.ipynb` (values 52, 55, 63, 93, 132, 180 ms) likely represents the **training epoch time** or **single-sample inference on a workstation CPU**, not the ESP32-S3 inference time. On the ESP32-S3 with TFLite Micro, actual inference time is expected to be higher due to the lack of hardware acceleration, limited clock speed, and the PSRAM latency for tensor arena access. Observed values in `services_ai.cpp` log output should be consulted for actual device-side timing.

---

*Last updated from source: `C_LSTM_QAT_8.ipynb`, `C_LSTM_QAT_16.ipynb`, `C_LSTM_QAT_32.ipynb`, `C_LSTM_QAT_64.ipynb`, `C_LSTM_QAT_96.ipynb`, `C_LSTM_QAT_128.ipynb`, `compare_model.ipynb`, `dummy_data.h`, `services_ai.cpp`, `services/ai_model/prepare_data.c`, `services/ai_model/prepare_data.h`, `app/ai_app.c`.*
