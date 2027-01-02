/* The Megler side of the pnsagent (microB) push bridge: app state/metadata, registration requests, message
 * consumption/acks, and click markers for notifications posted while the app is closed. */
#ifndef MEGLER_PUSHBRIDGE_H
#define MEGLER_PUSHBRIDGE_H

#include <stdbool.h>
#include <stddef.h>

void player_push_bridge_begin(const char *storage);
void player_push_state(const char *package, const char *state);
void player_push_metadata(const char *package, const char *label, const char *icon, const char *invocation, bool notifications);
void player_push_metadata_extra(const char *package, const char *label, const char *icon, const char *invocation, bool notifications,
                                int app_version, int target_sdk, const char *version_name);

typedef struct player_push_response_info {
    char id[128];
    char package[200];
    char token[1024];
    char error[256];
    bool ok;
    bool unregistered;
    bool deleted;
    long long updated;
} player_push_response_info;

typedef struct player_push_message {
    char id[128];
    char message_id[256];
    char persistent_id[256];
    char package[200];
    char from[256];
    char category[128];
    char token[1024];
    char state[16];
    char *payload;
    char *raw_data_base64;
    char *app_data;
    char *json;
    long long sent;
    long long ttl;
    long long received;
    bool notification;
} player_push_message;

typedef struct player_push_click {
    char package[200];
    char id[128];
    char message_id[256];
    char persistent_id[256];
    char from[256];
    char category[128];
    long long received;
    char *json;
} player_push_click;

typedef bool (*player_push_message_fn)(void *user, const player_push_message *message);

bool player_push_request(const char *package, const char *cert, const char *sender, int app_version, int target_sdk,
                         const char *info, const char *extras_json, bool delete, char *id_out, size_t id_cap);
bool player_push_response(const char *id, player_push_response_info *out);
bool player_push_ack(const char *id, const char *package, const char *status);
char *player_push_message_json(const char *id, const char *package);
bool player_push_stage_message(const player_push_message *message);
bool player_push_stage_click(const player_push_click *click, const char *message_json);
int player_push_drain(const char *package, const char *state, player_push_message_fn callback, void *user);
bool player_push_click_parse(const void *data, size_t len, player_push_click *out);
void player_push_click_free(player_push_click *click);
void player_push_message_free(player_push_message *message);

#endif
