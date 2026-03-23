#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c.h"
#include "esp_log.h"

#include "drivers_qmi8658.h"
#include "services_imu.h"
#include "services_flexsensor.h"
#include "services_lcd.h"

extern "C" void app_main() {
    ImuConfig imu_cfg = {};
    imu_cfg.i2c_port = I2C_NUM_0;
    imu_cfg.i2c_addr = 0x6B;
    imu_cfg.sda_pin = GPIO_NUM_15;
    imu_cfg.scl_pin = GPIO_NUM_14;
    imu_cfg.i2c_clk_hz = 100000;

    if (!imu_driver_init(&imu_cfg)) {
        ESP_LOGE("APP", "IMU init failed");
        vTaskDelete(nullptr);
    }

    ImuServiceConfig svc_cfg = {};
    svc_cfg.interval_ms = 100;
    svc_cfg.task_stack_bytes = 4096;
    svc_cfg.task_priority = 10;

    if (!imu_service_start(&svc_cfg)) {
        ESP_LOGE("APP", "IMU service start failed");
        vTaskDelete(nullptr);
    }

    FlexUartServiceConfig uart_cfg = {};
    uart_cfg.uart_port = UART_NUM_0;
    uart_cfg.baud_rate = 115200;
    uart_cfg.task_stack_bytes = 4096;
    uart_cfg.task_priority = 9;
    uart_cfg.interval_ms = 100;

    if (!flex_uart_service_start(&uart_cfg)) {
        ESP_LOGE("APP", "Flex UART service start failed");
        vTaskDelete(nullptr);
    }

    LcdServiceConfig lcd_cfg = {};
    lcd_cfg.task_stack_bytes = 4096;
    lcd_cfg.task_priority = 2;

    if (!lcd_service_start(&lcd_cfg)) {
        ESP_LOGE("APP", "LCD service start failed");
        vTaskDelete(nullptr);
    }
}
