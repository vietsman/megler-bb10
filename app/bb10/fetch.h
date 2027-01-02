/* An HTTPS GET into a file, and parts of a file (fetch.c). */
#ifndef PLAYER_FETCH_H
#define PLAYER_FETCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * `url` into the file `out`, whose SHA-256 has to be `sum` (in hex; NULL: any); the authorities' folder, or NULL for the Android root's.
 * One line on stdout says how it went. 0: all of it is there; 1: it is not.
 */
int player_fetch(const char *url, const char *out, const char *sum, const char *authorities);

/*
 * Parts of the file of `size` bytes at `url`, asked for one after the other over one connection for as long as the server keeps it. fetch_part hands the bytes `from` to `last` to
 * `add` as they come (which answers false where it has no room for them): 0, all of them came; 1, they will not; 2, the server gives no parts of it, or the file is another. `why` then
 * says so. fetch_parts_left: how much is still to come in all, by which a slow connection is worth being left for another.
 */
typedef struct fetch_parts fetch_parts;
typedef bool (*fetch_sink)(void *user, const void *p, size_t n);
fetch_parts *fetch_parts_open(const char *url, long long size, const char *authorities);
void fetch_parts_left(fetch_parts *s, long long left);
int fetch_part(fetch_parts *s, long long from, long long last, fetch_sink add, void *user, char *why, size_t why_cap);
int fetch_parts_requests(const fetch_parts *s);
void fetch_parts_close(fetch_parts *s);

/*
 * A TLS connection for something else than HTTP (megler-push), its server's certificate looked at as above. NULL: none, and `why` says why. fetch_tls_read waits `wait_ms` at the most:
 * how many bytes came, 0 none in that time, -1 the connection is over. fetch_tls_write: all of them, or false. fetch_tls_break: whoever waits in it on another thread hears that it is over.
 */
typedef struct fetch_tls fetch_tls;
fetch_tls *fetch_tls_open(const char *host, const char *port, const char *authorities, char *why, size_t why_cap);
int fetch_tls_read(fetch_tls *c, void *p, size_t n, int wait_ms);
bool fetch_tls_write(fetch_tls *c, const void *p, size_t n);
void fetch_tls_break(fetch_tls *c);
void fetch_tls_close(fetch_tls *c);

/* A SHA-256 (free()), and its text. */
typedef struct fetch_sum fetch_sum;
fetch_sum *fetch_sum_new(void);
void fetch_sum_add(fetch_sum *s, const void *p, size_t n);
void fetch_sum_text(fetch_sum *s, char text[65]);
/* The first eight bytes of these bytes' own, the first of them the lowest (a block's hash: blocks.h). */
uint64_t fetch_sum_first(const void *p, size_t n);

#endif
