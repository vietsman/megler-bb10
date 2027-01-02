/* A shell script run as root by BlackBerry 10's own helpers, where the phone is rooted (root.c: the player's, and megler-push's). */
#ifndef PLAYER_ROOT_H
#define PLAYER_ROOT_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

extern const char *const ROOT_HELPERS[];         /* where one may be; NULL ends them */
/* Its output (8 KB at the most) in `out`, or why it was not run; which way it went in *how ("self", a helper's path). Each may be NULL. */
bool root_run(const char *script, char *out, size_t cap, const char **how);

#endif
