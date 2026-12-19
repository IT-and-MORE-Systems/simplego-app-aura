// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_app.h"
static int fault(aura_app *a)
{
    a->state=APP_FAULT;
    a->ops.host.inhibit(a->ops.host.user);
    return SGSA_RESTORE;
}
bool aura_app_install(aura_app *a,const aura_app_ops *ops)
{
    if(!a || a->state!=APP_OFF || a->ops.policy || !ops || !ops->policy ||
       !ops->network_off || !ops->wipe_verified || !ops->detach || !ops->host.inhibit)
        return false;
    a->ops=*ops;
    return true;
}
bool aura_app_startup(aura_app *a)
{
    if(!a || !a->ops.policy || (a->state!=APP_OFF && a->state!=APP_STANDBY) ||
       !a->ops.policy(a->ops.host.user)) return false;
    a->state=APP_READY;
    return true;
}
int aura_app_scan(aura_app *a,const aura_live_config_t *cfg,uint64_t now)
{
    if(!a || !cfg || a->state!=APP_READY || cfg->generation<=a->generation ||
       !a->ops.policy(a->ops.host.user)) return SGSA_NOT_READY;
    a->generation=cfg->generation;
    int rc=aura_live_start_secure(&a->live,&a->ops.host,cfg,now);
    if(!rc) a->state=APP_SCAN;
    if(rc==SGSA_RESTORE) return fault(a);
    return rc;
}
int aura_app_stop(aura_app *a,aura_app_event e)
{
    if(!a || !a->ops.policy || e<APP_SHUTDOWN || e>APP_INTERRUPT ||
       a->state==APP_REMOVED || a->state==APP_FAULT ||
       (a->state==APP_DISABLED && e!=APP_REMOVE && e!=APP_WIPE) ||
       (a->state==APP_DRAIN && a->pending!=e)) return SGSA_INVALID;
    void *u=a->ops.host.user;
    if(a->state!=APP_DRAIN) {
        a->pending=e;
        a->state=APP_DRAIN;
        if(e==APP_DEACTIVATE || e==APP_REMOVE || e==APP_WIPE)
            a->failed=!a->ops.network_off(u);
        if(a->live) (void)aura_live_cancel(a->live);
    }
    int rc=aura_live_stop(&a->live);
    if(rc==SGSA_BUSY) return rc;
    if(rc || a->failed) return fault(a);
    if((e==APP_WIPE || e==APP_REMOVE) && !a->ops.wipe_verified(u)) return fault(a);
    if(e==APP_REMOVE && !a->ops.detach(u)) return fault(a);
    a->state=e==APP_REMOVE ? APP_REMOVED : e==APP_SLEEP ? APP_STANDBY :
             e==APP_INTERRUPT ? APP_STANDBY : e==APP_SHUTDOWN ? APP_OFF : APP_DISABLED;
    return SGSA_OK;
}
int aura_app_tick(aura_app *a,uint64_t now)
{
    if(!a) return SGSA_INVALID;
    if(a->state==APP_DRAIN) return aura_app_stop(a,a->pending);
    if(a->state!=APP_SCAN) return SGSA_NOT_READY;
    if(!a->ops.policy(a->ops.host.user)) {
        int stop=aura_app_stop(a,APP_INTERRUPT);
        return stop ? stop : SGSA_NO_CONSENT;
    }
    int rc=aura_live_tick(&a->live,now);
    if(rc==SGSA_RESTORE) return fault(a);
    if(rc==SGSA_BUSY) { a->pending=APP_INTERRUPT; a->state=APP_DRAIN; }
    else if(!a->live) a->state=APP_STANDBY;
    return rc;
}
