// SPDX-License-Identifier: AGPL-3.0-only
#include "internal.h"
#include "driver/uart.h"
#include "soc/uart_pins.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static bool send_record(const void *p, unsigned n)
{
    return uart_write_bytes(UART_NUM_0,p,n)==(int)n &&
           uart_wait_tx_done(UART_NUM_0,pdMS_TO_TICKS(150))==ESP_OK;
}

// One session per boot. A serial request never grants board authorization.
void aura_trial(void)
{
    const uart_config_t cfg={
        .baud_rate=115200, .data_bits=UART_DATA_8_BITS, .parity=UART_PARITY_DISABLE,
        .stop_bits=UART_STOP_BITS_1, .flow_ctrl=UART_HW_FLOWCTRL_DISABLE,
        .source_clk=UART_SCLK_DEFAULT
    };
    if (uart_param_config(UART_NUM_0,&cfg)!=ESP_OK ||
        uart_set_pin(UART_NUM_0,U0TXD_GPIO_NUM,U0RXD_GPIO_NUM,-1,-1)!=ESP_OK ||
        uart_driver_install(UART_NUM_0,512,0,0,NULL,0)!=ESP_OK) return;
    char request[8];
    if (!board_authorized()) {
        send_record("LOCKED\n",7);
        goto out;
    }
    if (!send_record("READY13\n",8) ||
        uart_read_bytes(UART_NUM_0,request,8,pdMS_TO_TICKS(30000))!=8 ||
        memcmp(request,"AURA13!\n",8)) goto out;
    if (aura_start()!=AURA_OK) {
        send_record("REFUSED\n",8);
        goto out;
    }
    bool ok = send_record("BEGIN13\n",8);
    int64_t start=esp_timer_get_time();
    for (unsigned i=0; ok && i<1350; ++i) {
        aura_frame_t frame;
        int64_t wait=start+100000LL*i-esp_timer_get_time();
        if (wait>0) vTaskDelay(pdMS_TO_TICKS((wait+999)/1000));
        uint32_t ack;
        ok = esp_timer_get_time()-start-100000LL*i<30000 &&
             aura_next(13,&frame)==AURA_OK &&
             send_record(frame.bytes,AURA_BYTES) &&
             uart_read_bytes(UART_NUM_0,&ack,4,pdMS_TO_TICKS(250))==4 &&
             ack==(0x41310000u+i);
    }
    aura_status_t stop=aura_stop();
    aura_report_t r=aura_report();
    if (ok && stop==AURA_OK && r.frames==1350 && r.cleanup_ok &&
        r.wifi_off && r.ble_idle && r.phy_free && !r.fault_latched)
        send_record("CLEAN13\n",8);
    else send_record("FAILED!\n",8);
out:
    uart_driver_delete(UART_NUM_0);
}
