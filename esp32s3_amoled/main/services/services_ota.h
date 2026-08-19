#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

bool ota_service_install(const char *https_url);
bool ota_service_confirm_running_image(void);

#ifdef __cplusplus
}
#endif
