#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Standard unsigned ESP-IDF app image; complete verification stays in the SDK. */
#define OTA_PREFIX_BYTES 288U
#define OTA_IMAGE_MAGIC 0xe9U
#define OTA_C3_CHIP_ID 5U
#define OTA_APP_DESC_MAGIC UINT32_C(0xabcd5432)

typedef enum {
    OTA_PREFIX_OK, OTA_PREFIX_SIZE, OTA_PREFIX_FORMAT,
    OTA_PREFIX_CHIP, OTA_PREFIX_HASH, OTA_PREFIX_PROJECT,
} ota_prefix_result_t;

ota_prefix_result_t ota_policy_check(const uint8_t *prefix, size_t prefix_size,
                                     size_t image_size, size_t slot_size);
const char *ota_policy_error(ota_prefix_result_t result);
