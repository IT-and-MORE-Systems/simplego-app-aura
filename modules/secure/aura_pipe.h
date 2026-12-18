// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
enum { AP_HEADER=16, AP_DATA=240, AP_MAX=256 };
typedef struct {
    uint32_t generation,tx,rx,ack;
    uint16_t used,offset,pending,done;
    uint8_t input[AP_DATA],output[AP_DATA];
    bool failed;
} aura_pipe_t;
// One serialized pump per direction pair. Input is a complete copied message.
// Take prioritizes cumulative ACK, then sends/retransmits oldest pending data.
bool aura_pipe_input(aura_pipe_t *,const uint8_t *,size_t);
size_t aura_pipe_take(aura_pipe_t *,uint8_t [AP_MAX]);
int aura_pipe_send(void *,const unsigned char *,size_t);
int aura_pipe_recv(void *,unsigned char *,size_t);
