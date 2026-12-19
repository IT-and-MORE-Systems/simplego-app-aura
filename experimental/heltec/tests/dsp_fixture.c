// SPDX-License-Identifier: AGPL-3.0-only
// Host-only heap, timer and UART substitutes. Emit only framed benchmark records.
#include "benchmark.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MALLOC_CAP_INTERNAL 1
#define MALLOC_CAP_8BIT 2
#define CONFIG_APP_BUILD_TYPE_PURE_RAM_APP 1
#define CONFIG_APP_NO_BLOBS 1
#define CONFIG_XTAL_FREQ 40
#define CONFIG_FREERTOS_UNICORE 1
#define CONFIG_IDF_TARGET_ESP32 1
#define ESP_OK 0
#define UART_NUM_0 0
#define U0TXD_GPIO_NUM 1
#define U0RXD_GPIO_NUM 3
#define UART_PIN_NO_CHANGE -1
#define UART_DATA_8_BITS 8
#define UART_PARITY_DISABLE 0
#define UART_STOP_BITS_1 1
#define UART_HW_FLOWCTRL_DISABLE 0
#define UART_SCLK_DEFAULT 1
#define pdMS_TO_TICKS(t) (t)
typedef int uart_port_t;
typedef struct { int baud_rate, data_bits, parity, stop_bits, flow_ctrl, source_clk; } uart_config_t;

static int64_t tick=0x100000000ll;
static unsigned allocation, records, releases;
static bool deny, corrupt, bad_request;
static FILE *wire;
static int64_t esp_timer_get_time(void) { return tick+=11; }
static unsigned heap_caps_get_free_size(unsigned c) { assert(c==3); return 120000-allocation; }
static unsigned heap_caps_get_largest_free_block(unsigned c) { return heap_caps_get_free_size(c)-10000; }
static unsigned heap_caps_get_minimum_free_size(unsigned c) { assert(c==3); return 100000; }
static unsigned uxTaskGetStackHighWaterMark(void *p) { assert(!p); return 6000; }
static bool heap_caps_check_integrity_all(bool b) { assert(!b); return !corrupt; }
static void *heap_caps_malloc(unsigned size, unsigned caps)
{
    assert(!allocation && size==16384 && caps==3);
    if (deny) return NULL;
    allocation=size;
    return malloc(size);
}
static void heap_caps_free(void *p)
{
    for (unsigned j=0;j<allocation;++j) assert(!((uint8_t*)p)[j]);
    ++releases;
    free(p);
    allocation=0;
}
static void vTaskDelay(int ticks) { tick+=ticks*1000; }
static int uart_param_config(int p,const uart_config_t *c)
{ assert(!p && c->baud_rate==115200); return 0; }
static bool linked;
static int uart_set_pin(int p,int tx,int rx,int rts,int cts)
{ assert(!p && tx==1 && rx==3 && rts==-1 && cts==-1); linked=true; return 0; }
static int uart_driver_install(int p,int a,int b,int c,void *q,int f)
{ assert(linked && !p && a==512 && !b && !c && !q && !f); return 0; }
static int uart_write_bytes(int p,const void *data,unsigned n)
{
    assert(!p);
    if (n==10) assert(!memcmp(data,"AURA-" BENCH_REQUEST "\n",10));
    else {
        assert(n==sizeof(bench_record_t) && fwrite(data,1,n,wire)==n);
        ++records;
    }
    return n;
}
static int uart_wait_tx_done(int p,int timeout) { assert(!p && timeout==500); return 0; }
static int uart_read_bytes(int p,void *buf,unsigned n,int t)
{
    assert(!p && n==12 && t==1000);
    memcpy(buf,bad_request ? "WRNG01234567":BENCH_REQUEST "01234567",12);
    return 12;
}
static void uart_driver_delete(int p) { assert(!p); }

#include "spectrum.c"
#include "benchmark.c"
#include "bench_uart.c"

int main(void)
{
    static const uint8_t id[8]="01234567";
    bench_record_t error;
    deny=true;
    assert(!bench_cycle(&error,id,0) && error.status==AURA_MEMORY && !allocation);
    deny=false;
    corrupt=true;
    assert(!bench_cycle(&error,id,0) && error.status==AURA_RELEASE && !allocation);
    corrupt=false;
    assert(!bench_cycle(&error,id,CYCLES));
    bad_request=true;
    app_main();
    assert(!records && !allocation);
    bad_request=false;
    wire=fopen("records.dat","wb");
    assert(wire);
    app_main();
    assert(fclose(wire)==0);
    assert(records==CYCLES && releases==CYCLES+1 && !allocation && spectrum_scratch_clean());
    printf("PASS DSP fixture, denied allocation, heap fault, scrub and %u complete UART records\n",records);
    return 0;
}
