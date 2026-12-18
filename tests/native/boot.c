// SPDX-License-Identifier: AGPL-3.0-only
#include "aura_boot.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

static int mode;
static unsigned calls;
static bool proof(void *u,uintptr_t base,size_t bytes)
{ (void)u;assert(base==0x40840000 && bytes==131072);return mode!=3; }
static bool give(void *u,uintptr_t base,uintptr_t end)
{ (void)u;assert(base==0x40840000 && end==0x40860000);++calls;return mode!=4; }
int main(int argc,char **argv)
{
    assert(argc==2);mode=atoi(argv[1]);
    aura_boot_ops_t ops={NULL,proof,give};
    assert(!aura_boot_held());
    aura_boot_state_t s=aura_boot_decide(&ops,mode!=2,mode==1);
    assert(s==(mode==1 ? AB_HELD : mode==0 ? AB_RETURNED : AB_BLOCKED));
    assert(aura_boot_decide(&ops,true,mode!=1)==AB_BLOCKED);
    assert(aura_boot_held()==(mode==1));
    assert(calls==(unsigned)(mode==0 || mode==4));
    uintptr_t begin,end;
    assert(aura_dump_window(0,4100,&begin,&end) && begin==0x40840000 && end==0x40844010);
    assert(aura_dump_window(65536,4100,&begin,&end) && begin==0x40850000 && end==0x40854010);
    assert(!aura_dump_window(65536,16385,&begin,&end));
    assert(!aura_dump_window(4,4096,&begin,&end));
    assert(!aura_dump_window(0,SIZE_MAX,&begin,&end));
    printf("PASS mode=%d state=%d heap_add_calls=%u second_decision=denied offset_geometry=checked\n",mode,s,calls);
}
