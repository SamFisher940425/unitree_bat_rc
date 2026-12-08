#pragma once

/* Experimental software guards, not measured thermal/electrical ratings. */
#define APP_DEFAULT_SHORT_MS 500U
#define APP_DEFAULT_RELEASE_MS 500U
#define APP_DEFAULT_LONG_MS 3000U
#define APP_SHORT_MIN_MS 50U
#define APP_SHORT_MAX_MS 1500U
#define APP_RELEASE_MIN_MS 50U
#define APP_RELEASE_MAX_MS 5000U
#define APP_LONG_MIN_MS 100U
#define APP_LONG_MAX_MS 5000U
/* Leave margin beyond the configured pulses for permitted scheduling lag. */
#define APP_MAX_CONTINUOUS_ON_MS 5500U
#define APP_MAX_TOTAL_ON_MS 7000U
#define APP_MAX_SEQUENCE_MS 13000U
#define APP_MAX_STEP_LAG_MS 200U
#define APP_MIN_BATTERY_MV 2700
#define APP_ACTION_MIN_BATTERY_MV APP_MIN_BATTERY_MV
#define APP_OTA_MIN_BATTERY_MV APP_MIN_BATTERY_MV
#define APP_SAMPLE_MAX_AGE_MS 5000
#define APP_OPERATION_CAPACITY 32
#define APP_REQUEST_ID_MAX 64
#define APP_TOKEN_BYTES 32
#define APP_TOKEN_HEX_LEN 64
#define APP_PROJECT_NAME "unitree_bat_rc"
