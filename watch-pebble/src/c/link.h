// link.h: the AppMessage link to the phone half (PebbleKit JS).
#pragma once
#include <stdint.h>

void link_init(void);
void link_deinit(void);
void link_send_sync(void);              // the exchange's events, one message each, then SYNC
void link_send_pick(const char *rids);  // one PICK message
void link_stop(void);                   // nothing more of the exchange goes out
