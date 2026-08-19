#include "services_radio_mode.h"

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "services_ai.h"
#include "services_ble_gatt.h"
#include "services_ble_hid_mouse.h"
#include "services_wifi.h"

namespace {
static RadioMode s_mode = RADIO_MODE_IDLE;
static SemaphoreHandle_t s_mutex = nullptr;

static void ensure_mutex()
{
    if (s_mutex == nullptr) {
        s_mutex = xSemaphoreCreateMutex();
    }
}
}  // namespace

bool radio_mode_enter_chat(void)
{
    ensure_mutex();
    if (s_mutex == nullptr) {
        return false;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    ble_gatt_service_set_enabled(false);
    ble_hid_mouse_set_enabled(false);
    ai_service_set_chat_mode(true);
    const bool ok = wifi_service_set_enabled(true);
    if (ok) {
        s_mode = RADIO_MODE_WIFI_CHAT;
    }
    xSemaphoreGive(s_mutex);
    return ok;
}

void radio_mode_leave_chat(void)
{
    ensure_mutex();
    if (s_mutex == nullptr) {
        return;
    }
    xSemaphoreTake(s_mutex, portMAX_DELAY);
    wifi_service_set_enabled(false);
    s_mode = RADIO_MODE_IDLE;
    xSemaphoreGive(s_mutex);
}

RadioMode radio_mode_get(void)
{
    return s_mode;
}
