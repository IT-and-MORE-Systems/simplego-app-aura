// SPDX-License-Identifier: AGPL-3.0-only
#include "sdkconfig.h"
#include "benchmark.h"
#include "driver/uart.h"
#include "soc/uart_pins.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>
#if !CONFIG_APP_BUILD_TYPE_PURE_RAM_APP || !CONFIG_APP_NO_BLOBS || CONFIG_ESP_WIFI_ENABLED || CONFIG_BT_ENABLED || CONFIG_ESP_PHY_ENABLED || CONFIG_AURA_BENCH_APPROVED
#error "Only the isolated RAM benchmark is allowed"
#endif
#if CONFIG_XTAL_FREQ != 40 || !CONFIG_FREERTOS_UNICORE || !CONFIG_IDF_TARGET_ESP32
#error "Incorrect board profile"
#endif

static bench_record_t record;

void app_main(void)
{
    const uart_port_t port=UART_NUM_0;
    const uart_config_t cfg={
        .baud_rate=115200, .data_bits=UART_DATA_8_BITS, .parity=UART_PARITY_DISABLE,
        .stop_bits=UART_STOP_BITS_1, .flow_ctrl=UART_HW_FLOWCTRL_DISABLE,
        .source_clk=UART_SCLK_DEFAULT
    };
    // IDF 6.1.1 bootloader_console_init releases both UART0 pins when
    // CONFIG_ESP_CONSOLE_NONE is set. Reconnect only the USB bridge pins.
    if (uart_param_config(port,&cfg)!=ESP_OK ||
        uart_set_pin(port,U0TXD_GPIO_NUM,U0RXD_GPIO_NUM,UART_PIN_NO_CHANGE,UART_PIN_NO_CHANGE)!=ESP_OK ||
        uart_driver_install(port,512,0,0,NULL,0)!=ESP_OK) return;
    // One finite request. No block transfer API and no device control commands.
    uint8_t request[12];
    for (unsigned n=0; n<30; ++n) {
        if (uart_write_bytes(port,"AURA-" BENCH_REQUEST "\n",10)!=10) break;
        int got=uart_read_bytes(port,request,sizeof request,pdMS_TO_TICKS(1000));
        if (!got) continue;
        if (got!=sizeof request || memcmp(request,BENCH_REQUEST,4)) break;
        for (unsigned j=0; j<CYCLES; ++j) {
            bool ok=bench_cycle(&record,request+4,j);
            if (uart_write_bytes(port,&record,sizeof record)!=sizeof record ||
                uart_wait_tx_done(port,pdMS_TO_TICKS(500))!=ESP_OK || !ok) break;
            vTaskDelay(pdMS_TO_TICKS(2));
        }
        break;
    }
    uart_driver_delete(port);
}
