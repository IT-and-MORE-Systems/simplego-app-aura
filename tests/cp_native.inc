// SPDX-License-Identifier: AGPL-3.0-only
// Compile the actual vendor peer registry and dispatch. Only the RPC wire,
// RTOS scheduling, key store and service ownership are test doubles.
static int start_secure(void);
static void drained(void);
static void good(unsigned);
static void join_tasks(void);
static unsigned other_calls,undo_count,ack_without_reply;
static bool reserved,collision,got_reply;
static uint8_t cp_reply[AUS_RESPONSE];
enum injection { NORMAL, QUEUE_FULL, BAD_LENGTH, SEND_ERROR, CANCEL_READY, BLOCKED,
                 STALE_THEN_GOOD, NO_HOOK, CLOCK_BACK, CANCEL_BEFORE_OPEN };
static enum injection inject;

static bool reserve(void *u,uint32_t id)
{
    (void)u;assert(id==AURA_CP_ROUTE);
    if (collision || reserved) return false;
    reserved=true;return true;
}
static void undo(void *u,uint32_t id)
{
    (void)u;assert(id==AURA_CP_ROUTE && reserved);
    reserved=false;++undo_count;
}
static void unrelated(uint32_t id,const uint8_t *p,size_t n,void *u)
{
    assert(id==7 && p && n==1 && *p==7 && u==&other_calls);
    ++other_calls;
}
static void check_unrelated(void)
{
    uint8_t value=7;
    unsigned before=other_calls;
    eh_cp_feat_peer_data_dispatch(7,&value,1);
    assert(other_calls==before+1);
}
static esp_err_t wire(uint32_t id,const uint8_t *p,size_t n)
{
    assert(id==AURA_CP_ROUTE && p && n==AUS_RESPONSE && !got_reply);
    if (inject==SEND_ERROR) return ESP_FAIL;
    if (inject==BLOCKED) {
        // Sender is still inside the SDK hook. Watchdog runs independently.
        uint8_t copy[AUS_RESPONSE];
        memcpy(copy,p,sizeof copy);
        now+=500000;
        aura_cp_worker_once();
        aura_cp_metrics_t m;
        aura_cp_metrics(&m);
        assert(aura_cp_state()==ACP_DRAINING && m.sending && m.source_closed);
        assert(!aura_cp_reap(gen));
        aura_cp_metrics(&m);
        assert(!m.registered && m.task_bytes==aura_cp_task_bytes());
        assert(!c6_live && loans==1 && !memcmp(copy,p,n));
        eh_cp_feat_peer_data_dispatch(AURA_CP_ROUTE,oldquery,sizeof oldquery);
        return ESP_FAIL;
    }
    memcpy(cp_reply,p,n);
    got_reply=true;
    return ESP_OK;
}
static void cp_setup(void)
{
    const aura_cp_platform_t ops={NULL,reserve,undo,timestamp};
    assert(!aura_cp_install(&ops) && !reserved && undo_count==1); // before vendor init
    assert(eh_cp_feat_peer_data_init()==ESP_OK);
    for (unsigned j=0;j<8;++j)
        assert(eh_cp_feat_peer_data_register_callback(j,unrelated,&other_calls)==ESP_OK);
    assert(!aura_cp_install(&ops) && !reserved && undo_count==2);
    check_unrelated();
    assert(eh_cp_feat_peer_data_register_callback(0,NULL,NULL)==ESP_OK);
    assert(eh_cp_feat_peer_data_register_callback(AURA_CP_ROUTE,unrelated,&other_calls)==ESP_OK);
    collision=true;
    assert(!aura_cp_install(&ops) && !reserved);
    collision=false;
    assert(eh_cp_feat_peer_data_register_callback(AURA_CP_ROUTE,NULL,NULL)==ESP_OK);
    assert(aura_cp_install(&ops) && reserved && !aura_cp_install(&ops));
    eh_cp_feat_peer_data_register_send_fn(wire);
    check_unrelated();
    printf("PASS real CP registry: startup, full table, collision denial, ownership and coexistence\n");
}
static bool cp_round_trip(const uint8_t q[64],uint8_t *p)
{
    uint8_t ephemeral[64];
    memcpy(ephemeral,q,sizeof ephemeral);
    got_reply=false;
    unsigned before=words_calls;
    if (inject==STALE_THEN_GOOD) {
        assert(memcmp(oldquery+4,q+4,16));
        eh_cp_feat_peer_data_dispatch(AURA_CP_ROUTE,oldquery,64);
    }
    eh_cp_feat_peer_data_dispatch(AURA_CP_ROUTE,ephemeral,inject==BAD_LENGTH ? 63 : 64);
    if (inject==QUEUE_FULL) eh_cp_feat_peer_data_dispatch(AURA_CP_ROUTE,ephemeral,64);
    memset(ephemeral,0,sizeof ephemeral);
    assert(!got_reply && words_calls==before); // no work in RX context
    if (inject==CLOCK_BACK) now-=10001;
    aura_cp_worker_once();
    assert(!got_reply);
    if (inject==CANCEL_READY) {
        assert(aura_cp_cancel(gen));
        aura_cp_worker_once();
    }
    if (inject==NO_HOOK) eh_cp_feat_peer_data_register_send_fn(NULL);
    aura_cp_sender_once();
    if (inject==NO_HOOK) eh_cp_feat_peer_data_register_send_fn(wire);
    aura_cp_worker_once();
    if (!got_reply) {
        if (aura_cp_state()==ACP_DRAINING) join_tasks();
        assert(aura_cp_state()==ACP_IDLE && !c6_live);
        return false;
    }
    memcpy(p,cp_reply,sizeof cp_reply);
    return true;
}
static void cp_additional(void)
{
    static const aura_cp_reason_t reasons[]={
        ACP_NONE,ACP_OVERFLOW,ACP_MALFORMED,ACP_SEND_FAILED,ACP_CANCEL,
        ACP_WATCHDOG,ACP_NONE,ACP_SEND_FAILED,ACP_WATCHDOG
    };
    aura_cp_metrics_t m;
    for (inject=QUEUE_FULL;inject<=CLOCK_BACK;inject++) {
        unsigned prior=words_calls;
        assert(!start_secure());
        now+=10000;
        int rc=aura_live_tick(&live,now);
        if (inject==STALE_THEN_GOOD) {
            assert(!rc && words_calls==prior+1);
            assert(!aura_live_stop(&live));
        } else {
            assert(rc==SGSA_SOURCE);
            aura_cp_metrics(&m);
            assert(m.reason==reasons[inject]);
        }
        if (inject==QUEUE_FULL || inject==BAD_LENGTH || inject==CLOCK_BACK)
            assert(words_calls==prior);
        drained();
        check_unrelated();
        eh_cp_feat_peer_data_dispatch(AURA_CP_ROUTE,oldquery,64);
        aura_cp_worker_once();
        assert(aura_cp_state()==ACP_IDLE);
    }
    inject=CANCEL_BEFORE_OPEN;
    assert(start_secure()==SGSA_NOT_READY);drained();
    aura_cp_metrics(&m);
    assert(m.reason==ACP_CANCEL && m.source_closed);
    inject=NORMAL;
    denies=4;
    assert(start_secure()==SGSA_NOT_READY);drained();denies=0;
    for (unsigned plan=0;plan<2;++plan) {
        limited=plan;
        unsigned base=posted;
        assert(!start_secure());
        for (unsigned sweep=0;sweep<130;++sweep) {
            scene=(sweep/20)%4;
            good(6);
            const aura_live_frame_t *v;
            aura_live_token_t t;
            assert(aura_live_frame_acquire_latest(live,&v,&t));
            assert(v->synthetic && v->bins==535 && v->channel_count==17);
            assert(t.frame_id==sweep+1 && v->coverage==(limited ? SGSA_PARTIAL : SGSA_FULL));
            if (limited) assert(v->db10[534]==SGSA_MISSING);
            if (sweep==129) assert(!aura_live_history_copy(live,127,&(sgsa_row_t){0},(int16_t[535]){0},535));
            assert(aura_live_frame_release(live,t));
        }
        assert(posted==base+130);
        assert(!aura_live_stop(&live));drained();
    }
    aura_cp_metrics(&m);
    // Only the old query injected DURING the next session reaches ingress.
    // Late dispatches while idle have no registered callback.
    assert(m.overflow==1 && m.stale==1 && m.stopped==stops && m.source_closed);
    assert(!m.readers && !m.registered && !m.task_bytes);
    assert(c6_peak==141828 && !c6_live && ack_without_reply>=7);
    printf("PASS early cancellation and %u RPC acknowledgements without a valid Aura reply\n",ack_without_reply);
    printf("PASS endpoint: 260 complete sweeps, 1560 tiles, both plans, 535 bins, 17 markers, bounded history\n");
    printf("PASS pressure, transient RX storage, send loss, blocked sender, pending cancellation, late ID, missing hook, clock rollback, allocation denial\n");
    printf("CP cumulative before final quarantine: queued=%u sent=%u stale=%u rejected=%u overflow=%u stopped=%u unrelated=%u peak_grants=%zu\n",
           m.queued,m.sent,m.stale,m.rejected,m.overflow,m.stopped,other_calls,c6_peak);
}
