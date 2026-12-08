#pragma once
#include "hal/adc_types.h"

/* GPIO mapping matches both 2026-12-08 netlists; numbers are GPIOs, not pads. */
#define BOARD_COIL_EN_GPIO 3                 /* U4 pad 6 -> R2 1k -> Q2 gate; switches boost return */
#define BOARD_COIL_ACTIVE_LEVEL 1
#define BOARD_COIL_INACTIVE_LEVEL 0
#define BOARD_BATTERY_ADC_GPIO 0             /* U4 pad 12, ADC1 channel 0 */
#define BOARD_BATTERY_ADC_CHANNEL 0
#define BOARD_BATTERY_ADC_ATTEN ADC_ATTEN_DB_12
#define BOARD_BATTERY_ADC_BITWIDTH ADC_BITWIDTH_12
#define BOARD_BATTERY_ADC_MAX_RAW ((1U << BOARD_BATTERY_ADC_BITWIDTH) - 1U)
/* R4/R8 are both 100k in the 2026-12-08 schematic and netlists. */
#define BOARD_BATTERY_DIVIDER_TOP_OHM 100000
#define BOARD_BATTERY_DIVIDER_BOTTOM_OHM 100000
#define BOARD_VBUS_DETECT_GPIO 1             /* U4 pad 13, CHR_DET */
/* Revised Q1 emitter to GND; R12 is base-to-GND. Bench measurements pending. */
#define BOARD_VBUS_ACTIVE_LEVEL 0
#define BOARD_CONFIG_KEY_GPIO 10             /* U4 pad 16 */
#define BOARD_CONFIG_KEY_ACTIVE_LEVEL 0
/* Weak pull-ups supplement the schematic's external 10k pull-ups. */
#define BOARD_DIGITAL_INPUT_PULLUP 1
#define BOARD_USB_DM_GPIO 18                 /* U4 pad 26 -> H2.3 */
#define BOARD_USB_DP_GPIO 19                 /* U4 pad 27 -> H2.2 */
#define BOARD_UART_RX_GPIO 20                /* U4 pad 30 -> H3.2 DEBUG_TX */
#define BOARD_UART_TX_GPIO 21                /* U4 pad 31 -> H3.3 DEBUG_RX */
#define BOARD_BOOT_GPIO 9                    /* U4 pad 23 -> H6.2 */
