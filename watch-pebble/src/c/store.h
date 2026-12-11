// store.h: the watch's storage, as core.c's CorePersist.
#pragma once
#include "core.h"

extern const CorePersist STORE;
void store_init(void);  // the layout version checked first: an older layout's data is cleared
