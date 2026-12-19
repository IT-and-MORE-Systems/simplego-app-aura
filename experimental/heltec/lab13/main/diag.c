// SPDX-License-Identifier: AGPL-3.0-only
#include "diag.h"
#include "driver/uart.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <stdio.h>
bool tracing;
void stage(const char *event,const char *function,long value)
{
    char line[128];
    int n=snprintf(line,sizeof line,"D13 %s %s %ld %lld %u\n",event,function,value,
                   (long long)esp_timer_get_time(),(unsigned)uxTaskGetStackHighWaterMark(NULL));
    if(n>0 && n<sizeof line && uart_write_bytes(0,line,n)==n)
        uart_wait_tx_done(0,pdMS_TO_TICKS(100));
}
