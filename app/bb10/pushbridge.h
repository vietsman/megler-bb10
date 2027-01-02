/* The Megler side of the pnsagent (microB) push bridge: app state/metadata, registration requests, message
 * consumption/acks, and click markers for notifications posted while the app is closed. */
#ifndef MEGLER_PUSHBRIDGE_H
#define MEGLER_PUSHBRIDGE_H

#include <stdbool.h>
#include <stddef.h>

void player_push_state(const char *package, const char *state);
void player_push_metadata(const char *package, const char *label, const char *icon, const char *invocation, bool notifications);

typedef struct player_push_response {
    char id[128];
    char package[200];
    char token[512];
    char error[256];
    bool ok;
    bool unregistered;
    bool deleted;
    long updated;
} player_push_response_info;

typedef struct player_push_message {
    char id[128];
    char message_id[256];
    char persistent_id[256];
    char package[200];
    char from[256];
    char category[128];
    char token[512];
    char *payload;
    char *raw_data_base64;
    char *app_data;
    long sent;
    long ttl;
    long received;
    bool notification;
} player_push_message;

typedef bool (*player_push_message_fn)(void *user, const player_push_message *message);

bool player_push_request(const char *package, const char *cert, const char *sender, int app_version, int target_sdk,
                         const char *info, const char *extras_json, bool delete, char *id_out, size_t id_cap);
bool player_push_response(const char *id, player_push_response_info *out);
bool player_push_ack(const char *id, const char *package, const char *status);
int player_push_drain(const char *package, const char *state, player_push_message_fn callback, void *user);
bool player_push_click(const void *data, size_t len, char *package, size_t package_cap, char *id, size_t id_cap);
void player_push_message_free(player_push_message *message);

#endif
