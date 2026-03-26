#include <cstring>
#include <cmath>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "freertos/queue.h"
#include "driver/i2c.h"
#include "SensorLib.h"
#include "SensorQMI8658.hpp"  // Ensure this path is correct
#include <cfloat> // Cần thiết cho FLT_MAX

// I2C configuration
#define I2C_MASTER_SCL 14
#define I2C_MASTER_SDA 15
#define I2C_MASTER_NUM I2C_NUM_0
#define QMI8658_ADDRESS 0x6B // Replace with your QMI8658 address
#define GYRO_DEADBAND 1.5f
// Các biến lưu giá trị Offset của Gyro
float gyro_offset_x = 0.0f;
float gyro_offset_y = 0.0f;
float gyro_offset_z = 0.0f;

#define CALIB_SAMPLES 200      // Số lượng mẫu cần lấy để tính trung bình
#define CALIB_DELAY_MS 10      // Thời gian trễ giữa mỗi lần đọc (10ms = 100Hz)
#define GYRO_NOISE_THRESH 5.0f // Ngưỡng dao động tối đa (độ/giây). Nếu vượt mức này sẽ calib lại
static const char *TAG = "QMI8658_KALMAN";

SensorQMI8658 qmi;
IMUdata acc;
IMUdata gyr;

// ---------------------------------------------------------
// 1. Định nghĩa Class Kalman Filter 1D
// ---------------------------------------------------------
class KalmanFilter1D {
private:
    float R; // Nhiễu đo lường
    float Q; // Nhiễu hệ thống
    float P; // Sai số ước lượng
    float P_init; // Lưu lại P ban đầu để dùng khi reset
    float X; // Giá trị ước lượng hiện tại
    bool initialized;

public:
    KalmanFilter1D(float r_measure, float q_process, float p_init =   3.0f) {
        this->R = r_measure;
        this->Q = q_process;
        this->P_init = p_init;
        this->P = p_init;
        this->initialized = false;
    }

    // Thêm hàm reset để xóa trạng thái cũ nếu quá trình calib bị hỏng do rung lắc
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

// ---------------------------------------------------------
// 2. Khởi tạo 6 bộ lọc Kalman
// ---------------------------------------------------------
float R_ACC = 0.1f;    float Q_ACC = 0.005f;
float R_GYRO = 0.8f;   float Q_GYRO = 0.001f;

KalmanFilter1D kf_acc_x(R_ACC, Q_ACC);
KalmanFilter1D kf_acc_y(R_ACC, Q_ACC);
KalmanFilter1D kf_acc_z(R_ACC, Q_ACC);

KalmanFilter1D kf_gyr_x(R_GYRO, Q_GYRO);
KalmanFilter1D kf_gyr_y(R_GYRO, Q_GYRO);
KalmanFilter1D kf_gyr_z(R_GYRO, Q_GYRO);

// ---------------------------------------------------------
// 3. Quá trình Calib dùng dữ liệu đã qua lọc Kalman
// ---------------------------------------------------------
void calibrate_gyro() {
    ESP_LOGI(TAG, "Bắt đầu Calib Gyro. VUI LÒNG GIỮ YÊN CẢM BIẾN...");
    
    int samples = 0;
    float sum_x = 0, sum_y = 0, sum_z = 0;
    
    float min_x = FLT_MAX, min_y = FLT_MAX, min_z = FLT_MAX;
    float max_x = -FLT_MAX, max_y = -FLT_MAX, max_z = -FLT_MAX;

    // Phải đảm bảo filter trống trước khi bắt đầu calib
    kf_gyr_x.reset();
    kf_gyr_y.reset();
    kf_gyr_z.reset();

    while (samples < CALIB_SAMPLES) {
        if (qmi.getDataReady() && qmi.getGyroscope(gyr.x, gyr.y, gyr.z)) {
            
            // BƯỚC 1: LỌC NHIỄU DỮ LIỆU THÔ NGAY LẬP TỨC
            float f_gyr_x = kf_gyr_x.update(gyr.x);
            float f_gyr_y = kf_gyr_y.update(gyr.y);
            float f_gyr_z = kf_gyr_z.update(gyr.z);
            
            // BƯỚC 2: TÌM MAX/MIN DỰA TRÊN DỮ LIỆU ĐÃ LỌC
            if (f_gyr_x > max_x) max_x = f_gyr_x;
            if (f_gyr_x < min_x) min_x = f_gyr_x;
            
            if (f_gyr_y > max_y) max_y = f_gyr_y;
            if (f_gyr_y < min_y) min_y = f_gyr_y;
            
            if (f_gyr_z > max_z) max_z = f_gyr_z;
            if (f_gyr_z < min_z) min_z = f_gyr_z;

            // Kiểm tra rung lắc trên dữ liệu đã lọc
            if ((max_x - min_x) > GYRO_NOISE_THRESH || 
                (max_y - min_y) > GYRO_NOISE_THRESH || 
                (max_z - min_z) > GYRO_NOISE_THRESH) {
                
                ESP_LOGW(TAG, "Phát hiện rung lắc! Đang khởi động lại quá trình Calib...");
                
                // Reset tiến trình
                samples = 0;
                sum_x = 0; sum_y = 0; sum_z = 0;
                min_x = FLT_MAX; min_y = FLT_MAX; min_z = FLT_MAX;
                max_x = -FLT_MAX; max_y = -FLT_MAX; max_z = -FLT_MAX;
                
                // Trọng tâm: Reset lại luôn cả bộ lọc Kalman để tránh trạng thái nhiễu tồn đọng
                kf_gyr_x.reset();
                kf_gyr_y.reset();
                kf_gyr_z.reset();
                
                vTaskDelay(pdMS_TO_TICKS(1000));
                ESP_LOGI(TAG, "Tiếp tục Calib, vui lòng giữ yên...");
                continue; 
            }

            // Cộng dồn dữ liệu ĐÃ LỌC vào tổng
            sum_x += f_gyr_x;
            sum_y += f_gyr_y;
            sum_z += f_gyr_z;
            samples++;
        }
        vTaskDelay(pdMS_TO_TICKS(CALIB_DELAY_MS));
    }

    // Tính toán Offset (Trung bình cộng)
    gyro_offset_x = sum_x / CALIB_SAMPLES;
    gyro_offset_y = sum_y / CALIB_SAMPLES;
    gyro_offset_z = sum_z / CALIB_SAMPLES;

    ESP_LOGI(TAG, "Calib Gyro Thành Công!");
    ESP_LOGI(TAG, "Offset X: %.3f | Offset Y: %.3f | Offset Z: %.3f", 
             gyro_offset_x, gyro_offset_y, gyro_offset_z);
}

void i2c_master_init() {
    i2c_config_t conf;
    conf.mode = I2C_MODE_MASTER;
    conf.sda_io_num = I2C_MASTER_SDA;
    conf.sda_pullup_en = GPIO_PULLUP_ENABLE;
    conf.scl_io_num = I2C_MASTER_SCL;
    conf.scl_pullup_en = GPIO_PULLUP_ENABLE;
    conf.master.clk_speed = 100000; 
    i2c_param_config(I2C_MASTER_NUM, &conf);
    i2c_driver_install(I2C_MASTER_NUM, conf.mode, 0, 0, 0);
}

void read_sensor_data(void* arg); 

void setup_sensor() {
    i2c_master_init();

    if (!qmi.begin(I2C_MASTER_NUM, QMI8658_ADDRESS, I2C_MASTER_SDA, I2C_MASTER_SCL)) {
        ESP_LOGE(TAG, "Failed to find QMI8658 - check your wiring!");
        vTaskDelete(NULL); 
    }

    ESP_LOGI(TAG, "Device ID: %x", qmi.getChipID());

    qmi.configAccelerometer(
        SensorQMI8658::ACC_RANGE_4G,
        SensorQMI8658::ACC_ODR_1000Hz,
        SensorQMI8658::LPF_MODE_0,
        true
    );

    qmi.configGyroscope(
        SensorQMI8658::GYR_RANGE_1024DPS,
        SensorQMI8658::GYR_ODR_7174_4Hz,
        SensorQMI8658::LPF_MODE_0,
        true
    );

    qmi.enableGyroscope();
    qmi.enableAccelerometer();

    // Gọi hàm calib ngay sau khi khởi động
    calibrate_gyro();

    ESP_LOGI(TAG, "Ready to read data...");
}

extern "C" void app_main() {
    setup_sensor();
    xTaskCreate(read_sensor_data, "sensor_read_task", 4096, NULL, 10, NULL);
}

void read_sensor_data(void* arg) {
    while (1) {
        if (qmi.getDataReady()) {
            
            if (qmi.getAccelerometer(acc.x, acc.y, acc.z)) {
                float f_acc_x = kf_acc_x.update(acc.x);
                float f_acc_y = kf_acc_y.update(acc.y);
                float f_acc_z = kf_acc_z.update(acc.z);
            } else {
                ESP_LOGE(TAG, "Failed to read accelerometer data");
            }

            if (qmi.getGyroscope(gyr.x, gyr.y, gyr.z)) {
                
                // BƯỚC 1: Lọc Kalman từ dữ liệu thô (tương tự như trong quá trình Calib)
                float f_gyr_x = kf_gyr_x.update(gyr.x);
                float f_gyr_y = kf_gyr_y.update(gyr.y);
                float f_gyr_z = kf_gyr_z.update(gyr.z);

                // BƯỚC 2: Trừ đi Offset sau khi đã lọc
                float final_gyr_x = f_gyr_x - gyro_offset_x;
                float final_gyr_y = f_gyr_y - gyro_offset_y;
                float final_gyr_z = f_gyr_z - gyro_offset_z;
                
                if (std::abs(final_gyr_x) < GYRO_DEADBAND) final_gyr_x = 0.0f;
                if (std::abs(final_gyr_y) < GYRO_DEADBAND) final_gyr_y = 0.0f;
                if (std::abs(final_gyr_z) < GYRO_DEADBAND) final_gyr_z = 0.0f;

                ESP_LOGI(TAG, "GYRO  Raw: %.1f, %.1f, %.1f | Filtered & Calibrated: %.1f, %.1f, %.1f", 
                         gyr.x, gyr.y, gyr.z, final_gyr_x, final_gyr_y, final_gyr_z);
            } else {
                ESP_LOGE(TAG, "Failed to read gyroscope data");
            }

        } else {
            ESP_LOGW(TAG, "Data not ready yet");
        }
        
        vTaskDelay(10 / portTICK_PERIOD_MS);
    }
}