"""Instrument only the lab translation units. Fail on missing call sites."""
from pathlib import Path
import re,sys
lab=Path(__file__).resolve().parent
out=Path(sys.argv[1])
for unit in ('receiver','trial','grant'):
    path=(lab/'main' if unit=='grant' else lab.parent/'main')/(unit+'.c')
    src=path.read_text()
    def change(a,b):
        global src
        assert src.count(a)==1,a
        src=src.replace(a,b)
    def calls(names):
        global src
        for name in names.split():
            pattern=r'(?<!\w)'+name+r'\((?!void\))[^()]*\)'
            src,n=re.subn(pattern,lambda m:f'TRACE({name}, {m[0]})',src)
            assert n,name
    if unit=='receiver':
        calls("""esp_wifi_init esp_wifi_set_storage esp_wifi_set_mode esp_wifi_start
            esp_wifi_get_mode esp_wifi_get_promiscuous esp_wifi_set_ps
            esp_wifi_set_promiscuous_filter esp_wifi_set_promiscuous esp_wifi_get_promiscuous_filter
            esp_bt_controller_get_status phy_get_modem_flag bank_safe esp_clk_xtal_freq
            heap_caps_get_free_size heap_caps_get_largest_free_block esp_event_loop_create_default
            esp_wifi_stop esp_wifi_deinit esp_event_loop_delete_default spectrum_shutdown board_authorized""")
        for fn,args in [('esp_chip_info','&chip'),('spectrum_init','')]:
            change(f'{fn}({args});',f'VOID_TRACE({fn},{fn}({args}));')
        for expr in ['boot_null(&driver)','passive(&driver)','wifi_off()','ble_idle()','exclusive()']:
            src=src.replace(expr,'TRACE('+expr.split('(')[0]+','+expr+')')
        change('report = (aura_report_t){ .before = memory() };',
               'stage("in","memory",0); report = (aura_report_t){ .before = memory() }; stage("out","memory",report.before.free_internal);')
        change('    report.running = memory();\n    report.setup_us',
               '    stage("in","running",0); report.running = memory(); stage("out","running",report.running.free_internal);\n    report.setup_us')
    elif unit=='grant':
        calls('esp_wifi_set_country_code esp_wifi_get_country __real_esp_wifi_start')
        change('#include "grant_pub.h"','#include "diag_pub.h"\n#include "esp_system.h"')
        change('bool granted=authenticate();','stage("boot","esp_reset_reason",esp_reset_reason());\n    bool granted=authenticate();')
    else:
        change('if (aura_start()!=AURA_OK) {','''stage("ack","AURA13",8);
    tracing=true;
    aura_status_t rc=TRACE(aura_start,aura_start());
    tracing=false;
    if (rc!=AURA_OK) {''')
        change('if (!send_record("READY13\\n",8) ||\n        uart_read_bytes(UART_NUM_0,request,8,pdMS_TO_TICKS(30000))!=8 ||\n        memcmp(request,"AURA13!\\n",8)) goto out;',
               '''if (!send_record("READY13\\n",8)) goto out;
    int count=uart_read_bytes(UART_NUM_0,request,8,pdMS_TO_TICKS(30000));
    if(count!=8 || memcmp(request,"AURA13!\\n",8)) {
        stage("reject","uart_read_bytes",count);
        goto out;
    }''')
    (out/(unit+'.c')).write_text('#include "diag.h"\n'+src)
