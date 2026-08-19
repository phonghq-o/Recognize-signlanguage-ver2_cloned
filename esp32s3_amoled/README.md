# Esp32s3 AMOLED - HAL/Drivers/Services/App

The standalone Gesture-to-AI chat implementation is documented in
[`docs/GESTURE_CHAT_IMPLEMENTATION.md`](docs/GESTURE_CHAT_IMPLEMENTATION.md).

The first five-word text-to-animation prototype is documented in
[`docs/TEXT_TO_ANIMATION_POC.md`](docs/TEXT_TO_ANIMATION_POC.md).

The bidirectional sign/speech Conversation feature is documented in
[`docs/TWO_WAY_CONVERSATION.md`](docs/TWO_WAY_CONVERSATION.md).

This folder follows a Layered Architecture (HAL/Drivers/Services/Application) layout.

## Blocks and call flow

```
┌──────────────────────────────┐
│ App                          │
│ app_main.cpp                 │
│ app_main()                   │
│ imu_driver_init()            │
│ imu_service_start()          │
└──────────────┬───────────────┘
               │
               v
┌──────────────────────────────┐
│ Services                     │
│ services_imu.cpp             │
│ imu_service_start()          │
│ imu_task()                   │
│ imu_driver_read()            │
└──────────────┬───────────────┘
               │
               v
┌──────────────────────────────┐
│ Drivers                      │
│ drivers_qmi8658.cpp          │
│ imu_driver_init()            │
│ imu_driver_read()            │
│ SensorQMI8658::*             │
└──────────────┬───────────────┘
               │
               v
┌──────────────────────────────┐
│ HAL                          │
│ hal_i2c.cpp                  │
│ hal_i2c_master_init()        │
└──────────────────────────────┘
```

## File structure

```
main/
  app_main.cpp          # Application entry and configuration
  hal_i2c.h
  hal_i2c.cpp            # I2C HAL
  drivers_qmi8658.h
  drivers_qmi8658.cpp    # QMI8658 IMU driver
  services_imu.h
  services_imu.cpp       # IMU service task
  CMakeLists.txt
```
