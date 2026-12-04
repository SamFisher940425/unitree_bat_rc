#include "ota_policy.h"
#include <string.h>
#include "app_limits.h"

static uint32_t little32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

ota_prefix_result_t ota_policy_check(const uint8_t *p, size_t size, size_t image_size, size_t slot_size)
{
    if (!p || size < OTA_PREFIX_BYTES || image_size < OTA_PREFIX_BYTES || image_size > slot_size)
        return OTA_PREFIX_SIZE;
    if (p[0] != OTA_IMAGE_MAGIC || !p[1] || p[1] > 16 ||
        little32(p + 28) < 256 || little32(p + 32) != OTA_APP_DESC_MAGIC)
        return OTA_PREFIX_FORMAT;
    if ((unsigned)p[12] + ((unsigned)p[13] << 8) != OTA_C3_CHIP_ID) return OTA_PREFIX_CHIP;
    if (p[23] != 1) return OTA_PREFIX_HASH;
    if (memcmp(p + 80, APP_PROJECT_NAME, sizeof(APP_PROJECT_NAME)) != 0) return OTA_PREFIX_PROJECT;
    return OTA_PREFIX_OK;
}

const char *ota_policy_error(ota_prefix_result_t result)
{
    static const char *const errors[] = {"ok", "invalid_image_size", "invalid_image_format",
        "wrong_chip", "image_hash_required", "wrong_project"};
    return result >= OTA_PREFIX_OK && result <= OTA_PREFIX_PROJECT ? errors[result] : "invalid_image";
}
