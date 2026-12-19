// SPDX-License-Identifier: AGPL-3.0-only
#include "internal.h"
#include "driver/uart.h"
#include "soc/uart_pins.h"
#include "esp_wifi.h"
#include "esp_timer.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "psa/crypto.h"
#include "grant_pub.h"
#include "sdkconfig.h"
#include <string.h>
#if CONFIG_AURA_BENCH_APPROVED || !CONFIG_IDF_TARGET_ESP32 || CONFIG_ESP_WIFI_NVS_ENABLED || CONFIG_ESP_PHY_CALIBRATION_AND_DATA_STORAGE
#error Invalid lab configuration
#endif

static TaskHandle_t holder;
static int64_t expires;
extern void aura_trial(void);

bool board_authorized(void)
{
    return holder && holder==xTaskGetCurrentTaskHandle() && esp_timer_get_time()<expires;
}

extern esp_err_t __real_esp_wifi_start(void);
esp_err_t __wrap_esp_wifi_start(void)
{
    // Called after RAM-only storage and NULL mode. Never override channel limits.
    if (!board_authorized() || esp_wifi_set_country_code("DE",false)!=ESP_OK)
        return ESP_FAIL;
    wifi_country_t c={0};
    if (esp_wifi_get_country(&c)!=ESP_OK || memcmp(c.cc,"DE",2) ||
        !c.schan || c.schan>13 || c.schan+c.nchan<=13) return ESP_FAIL;
    return __real_esp_wifi_start();
}

static bool authenticate(void)
{
    uint8_t challenge[40]="AURA13DE", sig[64];
    esp_fill_random(challenge+8,32);
    if (uart_write_bytes(0,challenge,sizeof challenge)!=sizeof challenge ||
        uart_read_bytes(0,sig,sizeof sig,pdMS_TO_TICKS(7000))!=sizeof sig) return false;
    psa_key_attributes_t attr=PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t key=0;
    psa_algorithm_t alg=PSA_ALG_ECDSA(PSA_ALG_SHA_256);
    psa_set_key_type(&attr,PSA_KEY_TYPE_ECC_PUBLIC_KEY(PSA_ECC_FAMILY_SECP_R1));
    psa_set_key_bits(&attr,256);
    psa_set_key_usage_flags(&attr,PSA_KEY_USAGE_VERIFY_MESSAGE);
    psa_set_key_algorithm(&attr,alg);
    if (psa_crypto_init()!=PSA_SUCCESS ||
        psa_import_key(&attr,pub,sizeof pub,&key)!=PSA_SUCCESS) return false;
    bool ok=psa_verify_message(key,alg,challenge,sizeof challenge,sig,sizeof sig)==PSA_SUCCESS;
    return psa_destroy_key(key)==PSA_SUCCESS && ok;
}

void app_main(void)
{
    const uart_config_t cfg={.baud_rate=115200,.data_bits=UART_DATA_8_BITS,
        .parity=UART_PARITY_DISABLE,.stop_bits=UART_STOP_BITS_1,
        .flow_ctrl=UART_HW_FLOWCTRL_DISABLE,.source_clk=UART_SCLK_DEFAULT};
    if (uart_param_config(0,&cfg)!=ESP_OK ||
        uart_set_pin(0,U0TXD_GPIO_NUM,U0RXD_GPIO_NUM,-1,-1)!=ESP_OK ||
        uart_driver_install(0,512,0,0,NULL,0)!=ESP_OK) return;
    bool granted=authenticate();
    if (uart_driver_delete(0)!=ESP_OK || !granted) return;
    holder=xTaskGetCurrentTaskHandle();
    expires=esp_timer_get_time()+145000000;
    aura_trial();
    holder=NULL;
    expires=0;
    aura_report_t r=aura_report();
    if ((r.frames!=1350 || !r.cleanup_ok) &&
        uart_driver_install(0,512,0,0,NULL,0)==ESP_OK) {
        const uint32_t status[]={0x31474144,r.cause,r.frames,r.setup_us,
            r.tune_us,r.capture_us,r.analysis_us,r.cleanup_ok,r.wifi_off,
            r.ble_idle,r.phy_free,r.before.largest_internal,r.before.free_internal};
        uart_write_bytes(0,status,sizeof status);
        uart_wait_tx_done(0,pdMS_TO_TICKS(100));
        uart_driver_delete(0);
    }
}
