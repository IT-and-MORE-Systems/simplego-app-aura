// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_pipe.h"
#include <string.h>
#include "mbedtls/ssl.h"

static uint32_t get(const uint8_t *p)
{ return p[0]|((uint32_t)p[1]<<8)|((uint32_t)p[2]<<16)|((uint32_t)p[3]<<24); }
static void put(uint8_t *p,uint32_t v)
{ for (int j=0;j<4;++j) p[j]=(uint8_t)(v>>(j*8)); }

bool aura_pipe_input(aura_pipe_t *a,const uint8_t *p,size_t n)
{
    if (!a || a->failed || !a->generation) return false;
    if (!p || n<AP_HEADER || n>AP_MAX || memcmp(p,"ATP1",4)) goto fail;
    if (get(p+4)!=a->generation) return false;
    uint32_t seq=get(p+8),len=get(p+12);
    if (!seq || len!=n-AP_HEADER) goto fail;
    if (!len) {
        if (seq<=a->tx) return true;
        if (!a->pending || seq!=a->tx+1) goto fail;
        a->tx=seq;
        a->done=a->pending;
        a->pending=0;
    } else if (seq<=a->rx) {
        a->ack=a->rx;
    } else {
        if (seq!=a->rx+1) goto fail;
        if (a->used) return false; // no credit, peer will retry
        memcpy(a->input,p+AP_HEADER,len);
        a->used=(uint16_t)len;
        a->offset=0;
        a->ack=a->rx=seq;
    }
    return true;
fail:
    a->failed=true;
    return false;
}

size_t aura_pipe_take(aura_pipe_t *a,uint8_t p[AP_MAX])
{
    if (!a || !p || a->failed || (!a->ack && !a->pending)) return 0;
    memcpy(p,"ATP1",4);
    put(p+4,a->generation);
    put(p+8,a->ack ? a->ack : a->tx+1);
    uint32_t len=a->ack ? 0 : a->pending;
    put(p+12,len);
    a->ack=0;
    memcpy(p+AP_HEADER,a->output,len);
    return AP_HEADER+len;
}

int aura_pipe_send(void *ctx,const unsigned char *p,size_t n)
{
    aura_pipe_t *a=ctx;
    if (!a || a->failed || !a->generation || !p || !n) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    if (a->done) {
        if (n<a->done || memcmp(a->output,p,a->done)) {
            a->failed=true;
            return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
        }
        int sent=a->done;
        a->done=0;
        return sent;
    }
    if (!a->pending) {
        if (a->tx==UINT32_MAX) { a->failed=true;return MBEDTLS_ERR_SSL_INTERNAL_ERROR; }
        a->pending=(uint16_t)(n>AP_DATA ? AP_DATA : n);
        memcpy(a->output,p,a->pending);
    }
    return MBEDTLS_ERR_SSL_WANT_WRITE;
}
int aura_pipe_recv(void *ctx,unsigned char *p,size_t n)
{
    aura_pipe_t *a=ctx;
    if (!a || a->failed || !p || !n) return MBEDTLS_ERR_SSL_INTERNAL_ERROR;
    if (!a->used) return MBEDTLS_ERR_SSL_WANT_READ;
    if (n>a->used) n=a->used;
    memcpy(p,a->input+a->offset,n);
    a->offset+=n;
    a->used-=n;
    return (int)n;
}
