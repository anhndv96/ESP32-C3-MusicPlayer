#pragma once

#ifdef __cplusplus
extern "C" {
#endif

bool wifi_init_sta(int timeout_ms);

void check_and_update_ota();

#ifdef __cplusplus
}
#endif
