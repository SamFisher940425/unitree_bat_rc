#include "ota_policy.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv)
{
    assert(argc == 2);
    FILE *image = fopen(argv[1], "rb");
    assert(image);
    uint8_t good[OTA_PREFIX_BYTES], changed[OTA_PREFIX_BYTES];
    assert(fread(good, 1, sizeof(good), image) == sizeof(good));
    assert(fseek(image, 0, SEEK_END) == 0);
    long length = ftell(image);
    assert(length > 0);
    fclose(image);
    const size_t slot = 0x1f0000;
    assert(ota_policy_check(good, sizeof(good), (size_t)length, slot) == OTA_PREFIX_OK);
    assert(ota_policy_check(NULL, sizeof(good), (size_t)length, slot) == OTA_PREFIX_SIZE);
    assert(ota_policy_check(good, sizeof(good) - 1, (size_t)length, slot) == OTA_PREFIX_SIZE);
    assert(ota_policy_check(good, sizeof(good), 0, slot) == OTA_PREFIX_SIZE);
    assert(ota_policy_check(good, sizeof(good), slot + 1, slot) == OTA_PREFIX_SIZE);
    memcpy(changed, good, sizeof(good)); changed[0] = 0;
    assert(ota_policy_check(changed, sizeof(changed), (size_t)length, slot) == OTA_PREFIX_FORMAT);
    memcpy(changed, good, sizeof(good)); changed[1] = 17;
    assert(ota_policy_check(changed, sizeof(changed), (size_t)length, slot) == OTA_PREFIX_FORMAT);
    memcpy(changed, good, sizeof(good)); changed[28] = changed[29] = changed[30] = changed[31] = 0;
    assert(ota_policy_check(changed, sizeof(changed), (size_t)length, slot) == OTA_PREFIX_FORMAT);
    memcpy(changed, good, sizeof(good)); changed[32] ^= 1;
    assert(ota_policy_check(changed, sizeof(changed), (size_t)length, slot) == OTA_PREFIX_FORMAT);
    memcpy(changed, good, sizeof(good)); changed[12] = 9;
    assert(ota_policy_check(changed, sizeof(changed), (size_t)length, slot) == OTA_PREFIX_CHIP);
    memcpy(changed, good, sizeof(good)); changed[13] = 1;
    assert(ota_policy_check(changed, sizeof(changed), (size_t)length, slot) == OTA_PREFIX_CHIP);
    memcpy(changed, good, sizeof(good)); changed[23] = 0;
    assert(ota_policy_check(changed, sizeof(changed), (size_t)length, slot) == OTA_PREFIX_HASH);
    memcpy(changed, good, sizeof(good)); changed[80] = 'X';
    assert(ota_policy_check(changed, sizeof(changed), (size_t)length, slot) == OTA_PREFIX_PROJECT);
    memcpy(changed, good, sizeof(good)); changed[80 + strlen("unitree_bat_rc")] = 'X';
    assert(ota_policy_check(changed, sizeof(changed), (size_t)length, slot) == OTA_PREFIX_PROJECT);
    puts("OTA policy: real app prefix accepted; size/format/chip/hash/project rejection checks passed");
    return 0;
}
