// SPDX-License-Identifier: AGPL-3.0-only
#pragma once
#include <stdbool.h>
void stage(const char *event, const char *function, long value);
extern bool tracing;
#define TRACE(fn, call) ({ if(tracing) stage("in",#fn,0); __auto_type result_ = (call); if(tracing) stage("out",#fn,(long)result_); result_; })
#define VOID_TRACE(fn, call) do { if(tracing) stage("in",#fn,0); call; if(tracing) stage("out",#fn,0); } while(0)
