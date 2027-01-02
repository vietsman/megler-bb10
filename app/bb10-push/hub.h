/* The chats of Megler's apps in the BlackBerry Hub (hub.c). */
#ifndef PUSH_HUB_H
#define PUSH_HUB_H
#include <stdbool.h>
#include <stddef.h>
#define HUB_MIME "application/x-megler-chat"
#define HUB_ENTRY "megler.chat:"
void hub_begin(void);           /* a thread of its own from now on */
bool hub_pressed(const char *data, int n, char *package, size_t cap, char *key, size_t key_cap);
void hub_wake(void);            /* something of the settings or of the apps is another: it looks */
#endif
