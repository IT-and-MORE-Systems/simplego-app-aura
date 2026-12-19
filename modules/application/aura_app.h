// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include "aura_live.h"
typedef enum { APP_OFF, APP_READY, APP_SCAN, APP_DRAIN, APP_STANDBY,
               APP_DISABLED, APP_REMOVED, APP_FAULT } aura_app_state;
typedef enum { APP_SHUTDOWN=1, APP_SLEEP, APP_DEACTIVATE, APP_REMOVE, APP_WIPE,
               APP_INTERRUPT } aura_app_event;
typedef struct {
    aura_live_host_t host;
    // Confirm local authorization and TOR_STRICT containment, never initiate networking.
    bool (*policy)(void *);
    // Block network activation and queued reconnects before deactivation or removal.
    bool (*network_off)(void *);
    // Erase and verify all Aura data and revoke outstanding storage keys.
    bool (*wipe_verified)(void *);
    bool (*detach)(void *);
} aura_app_ops;
typedef struct {
    aura_app_ops ops;
    aura_live_t *live;
    aura_app_state state;
    aura_app_event pending;
    uint32_t generation;
    bool failed;
} aura_app;
bool aura_app_install(aura_app *,const aura_app_ops *);
bool aura_app_startup(aura_app *);
int aura_app_scan(aura_app *,const aura_live_config_t *,uint64_t);
int aura_app_tick(aura_app *,uint64_t);
int aura_app_stop(aura_app *,aura_app_event);
