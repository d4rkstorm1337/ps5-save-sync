#ifndef PS5SYNC_WEB_H
#define PS5SYNC_WEB_H

#include "app.h"

int web_init(app_t *app, int port);
void web_poll(long now_ms_now);
void web_cleanup(void);

#endif
