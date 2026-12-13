/**
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file board_pins.h
 * @brief  GPIO map for BoardVRX_v2_p4 (ESP32-P4 + onboard ESP32-C6).
 *
 * Pin numbers below refer to ESP32-P4 GPIOs.
 */
#pragma once

/* ------------------------------------------------------------------ */
/* FPGA OSD link (hardware SPI, ESP32-P4 is master, FPGA is slave).    */
/* Protocol: CS low, byte0 = page_y (0..33), then 480 data bytes,      */
/* CS high. See display_fpga.h.                                       */
/* ------------------------------------------------------------------ */
#define PIN_FPGA_SPI_CLK    1
#define PIN_FPGA_SPI_MOSI   2
#define PIN_FPGA_SPI_CS     3
#define PIN_FPGA_SPI_MISO   20   /* unused by the FPGA protocol, reserved */

/* ------------------------------------------------------------------ */
/* Cooling fan: N-channel low-side switch, HIGH = on. Module pin 15    */
/* (net PA_CTRL on the JC-ESP32P4-M3, also the module's NS4150 STD).   */
/* ------------------------------------------------------------------ */
#define PIN_FAN            11

/* ------------------------------------------------------------------ */
/* Shared I2C bus: TVP5150 analog-video decoder + SSD1306 OLED.        */
/* ------------------------------------------------------------------ */
#define PIN_I2C_SDA        6
#define PIN_I2C_SCL        7

/* ------------------------------------------------------------------ */
/* RX5808 VTX receiver module (bit-banged 3-wire "SPI").              */
/* ------------------------------------------------------------------ */
#define PIN_RX5808_MOSI   10
#define PIN_RX5808_CS     8
#define PIN_RX5808_CLK    9

/* ------------------------------------------------------------------ */
/* Analog inputs (ESP32-P4 ADC2: GPIO49=CH0, GPIO50=CH1, GPIO51=CH2). */
/* ADC2 is usable here: the radio lives on the ESP32-C6, so there is  */
/* no ADC2/Wi-Fi conflict like on the classic ESP32.                  */
/* ------------------------------------------------------------------ */
#define PIN_ADC_BUTTON    49   /* resistive 3-position button (L/C/R)     */
#define PIN_ADC_RSSI      50   /* RSSI analog output from the VRX         */
#define PIN_ADC_BATTERY   51   /* battery voltage divider (not calibrated)*/

/* ------------------------------------------------------------------ */
/* microSD (SDMMC, 4-bit). NOTE: shares the physical SDMMC/SDIO host   */
/* controller with the ESP32-C6 link (esp-hosted) -- see sd_recorder.c.*/
/* ------------------------------------------------------------------ */
#define PIN_SD_PWR        45   /* load-switch enable, drive LOW to power  */
#define PIN_SD_CMD        44
#define PIN_SD_CLK        43
#define PIN_SD_D3         42
#define PIN_SD_D2         41
#define PIN_SD_D1         40
#define PIN_SD_D0         39

/* ------------------------------------------------------------------ */
/* 4-bit parallel video input to P4. See video_input.h for framing.  */
/* ------------------------------------------------------------------ */
#define PIN_VID_CLK       28   /* net Vid1:      gated nibble clock, 37.125 MHz */
#define PIN_VID_VALID     32   /* net Vid5: first/last nibble pulses */
#define PIN_VID_D0        30   /* net Vid3 */
#define PIN_VID_D1        29   /* net Vid2 */
#define PIN_VID_D2        37   /* net Vid_VSYNC */
#define PIN_VID_D3        26   /* net Vid_PCLK */
