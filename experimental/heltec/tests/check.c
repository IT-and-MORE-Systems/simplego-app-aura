// SPDX-License-Identifier: AGPL-3.0-only
// Included after the actual receiver, capture and spectrum translation units.
static aura_frame_t frame;

static void reset_board(enum fault which)
{
    assert(!owner && !loop_up && !lock_held);
    report = (aura_report_t){0}; // Simulate cold restart between injected faults.
    memset(regs,0,sizeof regs);
    memset(mock_bank,0,sizeof mock_bank);
    regs[0]=0x100;
    regs[3]=0x54321;
    regs[4]=0x1234;
    wifi=ble=started=enabled=bad_heap=low=false;
    phy=0;
    fault=which;
    if (fault==GAIN) regs[5]=1u<<23;
}

static void empty(const void *p,size_t n)
{
    const unsigned char *b=p;
    for (size_t j=0;j<n;++j) assert(!b[j]);
}

static void released(void)
{
    assert(!owner && !loop_up && !lock_held && !wifi && !ble && !phy);
    assert(regs[0]==0x100 && !regs[1] && regs[3]==0x54321 && regs[4]==0x1234);
    empty(mock_bank,sizeof mock_bank);
    empty(&scratch,sizeof scratch);
}

static void reject(enum fault f,aura_status_t expected)
{
    reset_board(f);
    memset(&frame,255,sizeof frame);
    assert(aura_start()==AURA_OK);
    assert(aura_next(6,&frame)==expected);
    empty(&frame,sizeof frame);
    if (expected==AURA_RELEASE) {
        assert(report.fault_latched && !report.cleanup_ok && aura_start()==AURA_RELEASE);
    } else {
        assert(report.cleanup_ok && report.cause==expected);
    }
    if (f==CLOCK_STUCK) assert(report.cause==AURA_RESTORE && (regs[4]&0xc000u));
    else if (f!=STUCK) released();
    else assert((regs[0]&0x60)==0x60 && (regs[1]>>31) && report.cause==AURA_RESTORE);
}

int main(void)
{
    if (!board_authorized()) {
        app_main();
        assert(bench.status==AURA_LOCKED && !bench.valid && !calls && !reads_wifi && !reads_ble);
        puts("PASS locked app_main, no driver calls");
        return 0;
    }
    reset_board(GOOD);
    for (unsigned raw=0; raw<1024; ++raw) {
        int value=raw<512 ? (int)raw : (int)raw-1024;
        uint32_t word=0xfab00000u | raw | ((1023u-raw)<<10);
        assert(lane(word)==value && lane(word>>10)==-1-value);
    }
    puts("PASS all 1024 signed I and Q codes with metadata");
    app_main();
    assert(bench.valid==6 && bench.status==AURA_OK && bench.stop_status==AURA_OK);
    assert(bench.report.frames==6 && bench.report.cleanup_ok);
    assert(bench.sweep_us>=55000);
    const unsigned starts[]={2400000000u,2417000000u,2429500000u,2444500000u,
                             2457000000u,2467000000u,2483500000u};
    for (unsigned j=0;j<6;++j) {
        tile_metrics_t m=bench.metrics[j];
        assert(m.first_hz==starts[j] && m.end_hz==starts[j+1]);
        assert(m.peak_bin==(j==0 ? 90 : j==5 ? 58 : 74) && m.peak_q6>m.floor_q6 && m.capture_us==103);
        aura_frame_t damaged=bench.tiles[j];
        // Force maximum energy into every discarded group, retaining a valid CRC.
        const unsigned first[]={3,32,16,16,32,16}, end[]={112,112,112,96,96,122};
        for (unsigned b=0;b<128;++b)
            if (b<first[j] || b>=end[j]) put(damaged.bytes+32+2*b,65535,2);
        put(damaged.bytes+288,aura_crc32(damaged.bytes,288),4);
        tile_metrics_t checked;
        assert(measure_tile(&damaged,j,band_tile(j,false),bench.report,&checked));
        assert(checked.peak_bin==m.peak_bin && checked.peak_q6==m.peak_q6 && checked.floor_q6==m.floor_q6);
        assert(!measure_tile(&damaged,6,band_tile(j,false),bench.report,&checked));
        assert(!measure_tile(&damaged,j,band_tile((j+1)%6,false),bench.report,&checked));
        damaged.bytes[68]^=1;
        assert(!measure_tile(&damaged,j,band_tile(j,false),bench.report,&m));
    }
    released();
    reset_board(BLE_STALE);
    app_main();
    assert(!bench.valid && bench.stop_status==AURA_RELEASE && bench.report.fault_latched);
    empty((const void *)bench.tiles,sizeof bench.tiles);
    calls=0;
    reset_board(GOOD);
    xtal=26000000;
    assert(aura_start()==AURA_LOCKED && !calls);
    xtal=40000000;
    identity.revision=101;
    assert(aura_start()==AURA_LOCKED && !calls);
    identity.revision=100;
    identity.model=0;
    assert(aura_start()==AURA_LOCKED && !calls);
    identity.model=CHIP_ESP32;
    wifi=true;
    assert(aura_start()==AURA_BUSY && !calls);
    wifi=false; ble=true;
    assert(aura_start()==AURA_BUSY && !calls);
    ble=false; phy=2;
    assert(aura_start()==AURA_BUSY && !calls);
    phy=0; bad_heap=true;
    assert(aura_start()==AURA_MEMORY && !calls);
    bad_heap=false; low=true;
    assert(aura_start()==AURA_MEMORY && !calls);
    released();
    reset_board(INIT_ERROR);
    assert(aura_start()==AURA_SETUP);
    released();
    reset_board(PASSIVE_ERROR);
    assert(aura_start()==AURA_SETUP);
    released();
    reset_board(GOOD);
    for (unsigned j=0;j<40;++j) {
        assert(aura_start()==AURA_OK && aura_start()==AURA_BUSY);
        if (j%2) {
            aura_request_stop();
            assert(aura_next(1,&frame)==AURA_CANCELLED);
        } else {
            assert(aura_next(7,&frame)==AURA_INVALID);
        }
        assert(aura_stop()==AURA_OK);
        released();
    }
    reject(TIMEOUT,AURA_TIMEOUT);
    reject(NO_TICK,AURA_TIMEOUT);
    reject(CANCEL,AURA_CANCELLED);
    reject(SHORT_COUNT,AURA_INVALID);
    reject(MISSED,AURA_INVALID);
    reject(TAIL,AURA_RELEASE);
    reject(CLOCK_STUCK,AURA_RELEASE);
    reject(NO_CHANGE,AURA_INVALID);
    reject(CLIP,AURA_INVALID);
    reject(TUNE_ERROR,AURA_TUNE);
    reject(GAIN,AURA_SETUP);
    reject(LOST_PHY,AURA_RELEASE);
    reject(STUCK,AURA_RELEASE);
    for (int j=WIFI_STALE;j<=RELEASE_ERROR;++j) {
        reset_board((enum fault)j);
        assert(aura_start()==AURA_OK);
        int a=reads_wifi, b=reads_ble;
        assert(aura_stop()==AURA_RELEASE && reads_wifi>a && reads_ble>b);
        assert(report.wifi_off==(j!=WIFI_STALE) && report.ble_idle==(j!=BLE_STALE));
        assert(report.phy_free==(j!=PHY_STALE) && !report.cleanup_ok && report.fault_latched);
        assert(aura_stop()==AURA_RELEASE && aura_start()==AURA_RELEASE);
    }
    reset_board(GOOD);
    assert(aura_start()==AURA_OK);
    FILE *f=fopen("tiles.bin","wb");
    assert(f);
    const unsigned tones[]={42, 1024-67, 254, 768, 368, 2};
    for (unsigned j=0;j<sizeof tones/sizeof *tones;++j) {
        tone=tones[j];
        assert(aura_next(1+5*(j%3),&frame)==AURA_OK);
        empty(mock_bank,sizeof mock_bank);
        empty(&scratch,sizeof scratch);
        assert(fwrite(&frame,1,sizeof frame,f)==sizeof frame);
    }
    assert(fclose(f)==0);
    assert(aura_stop()==AURA_OK && report.cleanup_ok && report.frames==6);
    assert(report.capture_us==103 && report.analysis_us && report.tune_us>=5000);
    released();
    /* Two sweeps, deliberately non-monotone channel order. Place a main lobe
     * on each side of all four cuts and at both outermost columns. */
    reset_board(GOOD);
    assert(aura_start()==AURA_OK);
    const unsigned plan[]={11,1,6,3,9, 9,3,6,1,11};
    const int offsets[]={-127,125,-191,-127,-191, 125,189,189,-255,253};
    f=fopen("overlap.bin","wb");
    assert(f);
    for (unsigned j=0;j<10;++j) {
        tone=(1024+offsets[j])%1024;
        assert(aura_next(plan[j],&frame)==AURA_OK);
        assert(channel_set==(int)plan[j]);
        empty(mock_bank,sizeof mock_bank);
        empty(&scratch,sizeof scratch);
        assert(fwrite(&frame,1,sizeof frame,f)==sizeof frame);
    }
    assert(!fclose(f) && aura_stop()==AURA_OK && report.cleanup_ok && report.frames==10);
    released();
    f=fopen("band.bin","wb");
    assert(f);
    for (unsigned restricted=0;restricted<2;++restricted) {
        reset_board(GOOD);
        assert(aura_start()==AURA_OK);
        const unsigned channels[]={1,3,6,9,11,13};
        const int stimulus[]={-255,102,-35,42,45,205, -306,-125,61,125,-125,293};
        for (unsigned j=0;j<12;++j) {
            unsigned i=j%6;
            int k=restricted && i==5 ? (j==5 ? 461 : 493) : stimulus[j];
            tone=(1024+k)%1024;
            assert(aura_next_band(i,restricted,&frame)==AURA_OK);
            assert((unsigned)channel_set==(restricted && i==5 ? 11 : channels[i]));
            empty(mock_bank,sizeof mock_bank);
            assert(fwrite(&frame,1,sizeof frame,f)==sizeof frame);
        }
        assert(!aura_stop() && report.cleanup_ok && report.frames==12);
        released();
    }
    assert(!fclose(f));
    reset_board(GOOD);
    assert(!aura_start());
    assert(aura_next_band(6,false,&frame)==AURA_INVALID);
    released();
    reset_board(TUNE_ERROR);
    assert(!aura_start());
    assert(aura_next_band(5,false,&frame)==AURA_TUNE && channel_set==13);
    empty(&frame,sizeof frame);
    released();
    puts("PASS admission, 40 restart cycles, timeout, lost owner, cancellation, guards, teardown and independent recovery");
    return 0;
}
