/* App state and metadata for mgcagent (native push backend): what the closed-app wake and notification paths need. */
#ifndef MEGLER_PUSHBRIDGE_H
#define MEGLER_PUSHBRIDGE_H

#include <stdbool.h>

void player_push_state(const char *package, const char *state);
void player_push_metadata(const char *package, const char *label, const char *icon, const char *invocation, bool notifications);

#endif
