// store.h: the watch's storage, as core.c's CorePersist.
#pragma once
#include "core.h"

extern const CorePersist STORE;
// The layout version checked first: another layout's data is cleared. False: storage can't be used
// this time (a key would not go, or the layout mark would not write).
bool store_init(void);
