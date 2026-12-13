/**
 * SPDX-License-Identifier: Apache-2.0
 */

#include "analog_in.h"
#include "esp_log.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "soc/soc_caps.h"
#include <stdbool.h>

static const char *TAG = "analog_in";

/* GPIO49/50/51 == ADC2 channel 0/1/2 on ESP32-P4. */
#define BUTTON_CH   ADC_CHANNEL_0
#define RSSI_CH     ADC_CHANNEL_1
#define BATTERY_CH  ADC_CHANNEL_2

#define ADC_ATTEN      ADC_ATTEN_DB_12
#define ADC_BITWIDTH   ADC_BITWIDTH_12

/* Used only if ADC calibration eFuses aren't burnt (adc_cali_* fails) --
 * keeps readings roughly usable instead of silently returning 0. */
#define ADC_FALLBACK_FULL_SCALE_MV  3300
#define ADC_FALLBACK_MAX_RAW        4095

/* Battery divider: Vbatt --[1M]-- node (GPIO51) --[470k]-- GND.
 * Vbatt = Vnode * (1M + 470k) / 470k. */
#define BATT_DIV_TOP_KOHM     1000
#define BATT_DIV_BOTTOM_KOHM  470

static adc_oneshot_unit_handle_t s_adc;
static adc_cali_handle_t s_cali_button;
static adc_cali_handle_t s_cali_battery;

static adc_cali_handle_t create_cali(adc_channel_t chan)
{
    adc_cali_handle_t handle = NULL;
    adc_cali_curve_fitting_config_t cfg = {
        .unit_id = ADC_UNIT_2,
        .chan = chan,
        .atten = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH,
    };
    esp_err_t ret = adc_cali_create_scheme_curve_fitting(&cfg, &handle);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "ADC calibration unavailable for channel %d (%s) -- "
                 "falling back to an uncalibrated linear scale", chan, esp_err_to_name(ret));
        return NULL;
    }
    return handle;
}

esp_err_t analog_in_init(void)
{
    if (s_adc) {
        return ESP_OK;
    }

    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = ADC_UNIT_2,
    };
    esp_err_t ret = adc_oneshot_new_unit(&unit_cfg, &s_adc);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_new_unit failed: %s", esp_err_to_name(ret));
        return ret;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH,
    };
    adc_oneshot_config_channel(s_adc, BUTTON_CH, &chan_cfg);
    adc_oneshot_config_channel(s_adc, RSSI_CH, &chan_cfg);
    adc_oneshot_config_channel(s_adc, BATTERY_CH, &chan_cfg);

    s_cali_button  = create_cali(BUTTON_CH);
    s_cali_battery = create_cali(BATTERY_CH);

    ESP_LOGI(TAG, "ADC2 ready (button/rssi/battery = CH0/CH1/CH2)");
    return ESP_OK;
}

/* adc_oneshot_read() failing (vs. just reading an unexpected value) would
 * otherwise be silently indistinguishable from "0 mV" -- log it once per
 * channel when it starts/stops failing instead of spamming at the ~50 Hz UI
 * tick rate. */
static bool s_chan_failing[SOC_ADC_MAX_CHANNEL_NUM];

static int read_raw(adc_channel_t ch)
{
    int raw = 0;
    esp_err_t ret = s_adc ? adc_oneshot_read(s_adc, ch, &raw) : ESP_ERR_INVALID_STATE;

    bool failing = (ret != ESP_OK);
    if (ch < SOC_ADC_MAX_CHANNEL_NUM && failing != s_chan_failing[ch]) {
        s_chan_failing[ch] = failing;
        if (failing) {
            ESP_LOGW(TAG, "adc_oneshot_read(ch=%d) failing: %s", ch, esp_err_to_name(ret));
        } else {
            ESP_LOGI(TAG, "adc_oneshot_read(ch=%d) recovered", ch);
        }
    }

    return (ret == ESP_OK) ? raw : 0;
}

static int read_mv(adc_channel_t ch, adc_cali_handle_t cali)
{
    int raw = read_raw(ch);
    int mv;
    if (cali && adc_cali_raw_to_voltage(cali, raw, &mv) == ESP_OK) {
        return mv;
    }
    return (raw * ADC_FALLBACK_FULL_SCALE_MV) / ADC_FALLBACK_MAX_RAW;
}

int analog_read_button(void)
{
    return read_mv(BUTTON_CH, s_cali_button);
}

int analog_read_rssi(void)
{
    return read_raw(RSSI_CH);
}

int analog_read_battery_mv(void)
{
    int node_mv = read_mv(BATTERY_CH, s_cali_battery);
    return (node_mv * (BATT_DIV_TOP_KOHM + BATT_DIV_BOTTOM_KOHM)) / BATT_DIV_BOTTOM_KOHM;
}
