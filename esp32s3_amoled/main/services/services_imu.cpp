#include <math.h>

#include <cfloat>
#include <cmath>
#include <inttypes.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "nvs.h"

#include "services_imu.h"
#include "drivers_qmi8658.h"
#include "services_lcd.h"
#include <cstring>
#include "services_flexsensor.h"
#include "ai_model/prepare_data.h"
#if CONFIG_AURA_PROFILE_GESTURE_BLE
#include "services_ble_gatt.h"
#include "services_ble_hid_mouse.h"
#endif
// Biến lưu giá trị IMU mới nhất
static float latest_ax = 0.0f, latest_ay = 0.0f, latest_az = 0.0f;
static float latest_gx = 0.0f, latest_gy = 0.0f, latest_gz = 0.0f;

extern "C" void get_latest_gyro(float* gx, float* gy, float* gz) {
    if (gx) *gx = latest_gx;
    if (gy) *gy = latest_gy;
    if (gz) *gz = latest_gz;
}

extern "C" void get_latest_imu(float* ax, float* ay, float* az, float* gx, float* gy, float* gz) {
    if (ax) *ax = latest_ax;
    if (ay) *ay = latest_ay;
    if (az) *az = latest_az;
    if (gx) *gx = latest_gx;
    if (gy) *gy = latest_gy;
    if (gz) *gz = latest_gz;
}

static const char *TAG = "IMU_SERVICE";
static constexpr BaseType_t IMU_TASK_CORE = 0;

// 1. CHUYỂN CLASS ĐỊNH NGHĨA LÊN TRƯỚC KHI KHỞI TẠO BIẾN
class KalmanFilter1D {
private:
    float R; // Nhiễu đo lường
    float Q; // Nhiễu hệ thống
    float P; // Sai số ước lượng
    float P_init; // Lưu lại P ban đầu để dùng khi reset
    float X; // Giá trị ước lượng hiện tại
    bool initialized;

public:
    KalmanFilter1D(float r_measure, float q_process, float p_init = 3.0f) {
        this->R = r_measure;
        this->Q = q_process;
        this->P_init = p_init;
        this->P = p_init;
        this->initialized = false;
    }

    void reset() {
        this->initialized = false;
        this->P = this->P_init;
    }

    float update(float measurement) {
        if (!initialized) {
            X = measurement;
            initialized = true;
            return X;
        }
        
        P = P + Q;
        float K = P / (P + R); 
        X = X + K * (measurement - X); 
        P = (1.0f - K) * P; 

        return X;
    }
};



// 2. CHUẨN HÓA VÀ GỘP KHAI BÁO BIẾN KALMAN
float R_ACC = 0.3f;    float Q_ACC = 0.1f;
float R_GYRO = 0.3f;   float Q_GYRO = 0.1f;

static KalmanFilter1D kf_ax(R_ACC, Q_ACC);
static KalmanFilter1D kf_ay(R_ACC, Q_ACC);
static KalmanFilter1D kf_az(R_ACC, Q_ACC);

static KalmanFilter1D kf_gx(R_GYRO, Q_GYRO);
static KalmanFilter1D kf_gy(R_GYRO, Q_GYRO);
static KalmanFilter1D kf_gz(R_GYRO, Q_GYRO);

static float gyro_offset_x = 0.0f, gyro_offset_y = 0.0f, gyro_offset_z = 0.0f;
static bool gyro_calibrated = false;
static volatile bool s_calibration_requested = false;
static volatile bool s_calibrating = false;
static volatile uint32_t s_calibration_done_count = 0;

static constexpr const char *IMU_NVS_NAMESPACE = "imu_cal";
static constexpr const char *IMU_NVS_KEY_OFFSETS = "gyro_off";

struct ImuGyroOffsets {
    float x;
    float y;
    float z;
};

struct YawPitchRoll {
    float yaw;
    float pitch;
    float roll;
};

// Hàm tính toán Yaw-Pitch-Roll từ accel và gyro (6 trục)
// dt: thời gian giữa 2 lần gọi (giây)
static YawPitchRoll compute_yaw_pitch_roll(float ax, float ay, float az, float gx, float gy, float gz, float dt) {
    static float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
    // Tính pitch, roll từ accel (đơn giản, không bù nhiễu)
    float pitch_acc = atan2f(-ax, sqrtf(ay * ay + az * az)) * 180.0f / M_PI;
    float roll_acc  = atan2f(ay, az) * 180.0f / M_PI;
    // Tích phân gyro cho yaw
    yaw += gz * dt;
    // Kết hợp gyro/accel cho pitch, roll (complementary filter)
    const float alpha = 0.02f;
    pitch = alpha * (pitch + gy * dt) + (1.0f - alpha) * pitch_acc;
    roll  = alpha * (roll  + gx * dt) + (1.0f - alpha) * roll_acc;
    // Đảm bảo yaw trong [-180, 180]
    // if (yaw > 180.0f) yaw -= 360.0f;
    // if (yaw < -180.0f) yaw += 360.0f;
    return {yaw, pitch, roll};
}

// Calibration function (blocking, gọi khi khởi động service)
static void calibrate_gyro() {
    const int CALIB_SAMPLES = 500;
    const float GYRO_NOISE_THRESH = 10.0f;
    int samples = 0;
    float sum_x = 0, sum_y = 0, sum_z = 0;
    float min_x = FLT_MAX, min_y = FLT_MAX, min_z = FLT_MAX;
    float max_x = -FLT_MAX, max_y = -FLT_MAX, max_z = -FLT_MAX;
    
    kf_gx.reset(); kf_gy.reset(); kf_gz.reset();
    ESP_LOGI(TAG, "Calibrating Gyro (service)...");
    
    while (samples < CALIB_SAMPLES) {
        ImuSample s{};
        if (imu_driver_read(&s) && s.data_ready) {
            float fx = kf_gx.update(s.gx);
            float fy = kf_gy.update(s.gy);
            float fz = kf_gz.update(s.gz);
            
            if (fx > max_x) max_x = fx; 
            if (fx < min_x) min_x = fx;
            if (fy > max_y) max_y = fy;
            if (fy < min_y) min_y = fy;
            if (fz > max_z) max_z = fz; 
            if (fz < min_z) min_z = fz;
            
            if ((max_x - min_x) > GYRO_NOISE_THRESH || 
                (max_y - min_y) > GYRO_NOISE_THRESH || 
                (max_z - min_z) > GYRO_NOISE_THRESH) {
                
                samples = 0; sum_x = 0; sum_y = 0; sum_z = 0;
                min_x = FLT_MAX; min_y = FLT_MAX; min_z = FLT_MAX;
                max_x = -FLT_MAX; max_y = -FLT_MAX; max_z = -FLT_MAX;
                
                kf_gx.reset(); kf_gy.reset(); kf_gz.reset();
                vTaskDelay(pdMS_TO_TICKS(1000));
                ESP_LOGW(TAG, "IMU CALIB: Movement detected, restarting...");
                continue;
            }
            sum_x += fx; sum_y += fy; sum_z += fz; samples++;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    
    gyro_offset_x = sum_x / CALIB_SAMPLES;
    gyro_offset_y = sum_y / CALIB_SAMPLES;
    gyro_offset_z = sum_z / CALIB_SAMPLES;
    gyro_calibrated = true;
    
    ESP_LOGI(TAG, "IMU CALIB: Done. Offset: %.3f %.3f %.3f", gyro_offset_x, gyro_offset_y, gyro_offset_z);
}

static bool load_gyro_offsets_from_nvs() {
    nvs_handle_t handle = 0;
    esp_err_t err = nvs_open(IMU_NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err != ESP_OK) {
        return false;
    }

    ImuGyroOffsets offsets = {};
    size_t len = sizeof(offsets);
    err = nvs_get_blob(handle, IMU_NVS_KEY_OFFSETS, &offsets, &len);
    nvs_close(handle);
    if (err != ESP_OK || len != sizeof(offsets)) {
        return false;
    }

    gyro_offset_x = offsets.x;
    gyro_offset_y = offsets.y;
    gyro_offset_z = offsets.z;
    gyro_calibrated = true;
    ESP_LOGI(TAG, "IMU CALIB: Loaded offsets from NVS");
    return true;
}

static bool save_gyro_offsets_to_nvs() {
    nvs_handle_t handle = 0;
    esp_err_t err = nvs_open(IMU_NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        return false;
    }

    ImuGyroOffsets offsets = {gyro_offset_x, gyro_offset_y, gyro_offset_z};
    err = nvs_set_blob(handle, IMU_NVS_KEY_OFFSETS, &offsets, sizeof(offsets));
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "IMU CALIB: Failed to save offsets (%s)", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "IMU CALIB: Offsets saved to NVS");
    return true;
}

static ImuServiceConfig s_cfg = {};

static void imu_task(void *arg) {
    (void)arg;

    load_gyro_offsets_from_nvs();

    ImuSample sample = {};
    const TickType_t delay_ticks = pdMS_TO_TICKS(s_cfg.interval_ms);
    TickType_t last_wake_tick = xTaskGetTickCount();
    TickType_t last_time_us = last_wake_tick;
    while (true) {
        if (s_calibration_requested) {
            s_calibration_requested = false;
            s_calibrating = true;
            calibrate_gyro();
            save_gyro_offsets_to_nvs();
            __atomic_add_fetch(&s_calibration_done_count, 1U, __ATOMIC_RELAXED);
            s_calibrating = false;
        }

        if (imu_driver_read(&sample)) {
            if (!sample.data_ready) {
                ESP_LOGW(TAG, "Data not ready yet");
                lcd_service_set_imu_values(0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false);
            } else {
                // Áp dụng Kalman cho accel
                float f_ax = kf_ax.update(sample.ax);
                float f_ay = kf_ay.update(sample.ay);
                float f_az = kf_az.update(sample.az);
                
                // Áp dụng Kalman và bù offset cho gyro
                float f_gx = kf_gx.update(sample.gx - gyro_offset_x) ;
                float f_gy = kf_gy.update(sample.gy - gyro_offset_y);
                float f_gz = kf_gz.update(sample.gz - gyro_offset_z);
                
                // Deadband cho gyro
                if (std::abs(f_gx) < 3.0f) f_gx = 0.0f;
                if (std::abs(f_gy) < 3.0f) f_gy = 0.0f;
                if (std::abs(f_gz) < 3.0f) f_gz = 0.0f;

                // Cập nhật giá trị IMU mới nhất cho BLE HID Mouse và AI
                latest_ax = f_ax;
                latest_ay = f_ay;
                latest_az = f_az;
                latest_gx = f_gx;
                latest_gy = f_gy;
                latest_gz = f_gz;

                int64_t current_time_us = xTaskGetTickCount();
                float dt = (float)(current_time_us - last_time_us) / 1000.0f;
                last_time_us = current_time_us;
                // Update the local UI in both profiles and BLE only in the
                // dedicated gesture/BLE product image.
                YawPitchRoll ypr = compute_yaw_pitch_roll(f_ax, f_ay, f_az, f_gx, f_gy, f_gz, dt);
                // ESP_LOGI(TAG,"YPR: %.1f, %.1f, %.1f",
                //          ypr.yaw, ypr.pitch, ypr.roll);
                lcd_service_set_imu_values(f_ax, f_ay, f_az, f_gx, f_gy, f_gz, sample.temperature_c, true);
                float flex_values[FLEX_SENSOR_COUNT] = {0.0f};
                if (!get_latest_flex_values_normalized(flex_values, FLEX_SENSOR_COUNT)) {
                    memset(flex_values, 0, sizeof(flex_values));
                }
                push_sample(f_ax, f_ay, f_az, f_gx, f_gy, f_gz, flex_values, FLEX_SENSOR_COUNT);
#if CONFIG_AURA_PROFILE_GESTURE_BLE
                ble_gatt_service_update_imu(f_ax, f_ay, f_az, f_gx, f_gy, f_gz, ypr.yaw, ypr.pitch, ypr.roll);
                if (ble_hid_mouse_is_enabled()) {
                    ble_hid_mouse_update_from_gyro(f_gx, f_gy, f_gz);
                }
#else
                (void)ypr;
#endif
            }
        } else {
            ESP_LOGE(TAG, "Failed to read IMU data");
        }
        // Giữ tần số lấy mẫu ổn định
        vTaskDelayUntil(&last_wake_tick, delay_ticks);
    }
}

bool imu_service_start(const ImuServiceConfig *cfg) {
    if (cfg == nullptr || cfg->interval_ms == 0) {
        return false;
    }

    s_cfg = *cfg;

    BaseType_t ok = xTaskCreatePinnedToCore(
        imu_task,
        "imu_service_task",
        s_cfg.task_stack_bytes,
        nullptr,
        s_cfg.task_priority,
        nullptr,
        IMU_TASK_CORE);

    return ok == pdPASS;
}

extern "C" bool imu_service_request_calibration(void) {
    s_calibration_requested = true;
    return true;
}

extern "C" bool imu_service_is_calibrating(void) {
    return s_calibrating;
}

extern "C" uint32_t imu_service_get_calibration_done_count(void) {
    return s_calibration_done_count;
}
