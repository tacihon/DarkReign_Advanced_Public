#pragma once

#if defined(DARKREIGN_RUNTIME_DATA)
// The standalone Linux link does not contain the Detours instrumentation.
#define DK_HIT(name) ((void)0)
#else
#include "re_hooks.h"
#endif
