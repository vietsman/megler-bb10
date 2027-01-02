/*
 * The Megler side of the pnsagent (microB) push bridge, kept in account system data rather than user-visible shared
 * storage:
 *
 *   /accounts/1000/sysdata/pnsagent/bridge/state/<package>     the app's last state: start, foreground, background or
 *                                                               exit, its pid and time
 *   /accounts/1000/sysdata/pnsagent/bridge/apps/<package>.json what pnsagent needs to notify or wake the app while it
 *                                                               is closed: package, label, icon path, invoke target
 *                                                               (megler.<package>.open) and whether notifications are allowed
 *   .../requests/<id>.json                                      registration/unregistration requests Megler writes for
 *                                                               pnsagent (cert, sender, app_version, target_sdk, info, extras, delete)
 *   .../responses/<id>.json                                     pnsagent's answer (ok, token, unregistered, error); Megler
 *                                                               reads and unlinks it
 *   .../messages/<id>.json                                      FCM messages pnsagent writes; Megler consumes them and
 *                                                               writes an ack
 *   .../acks/<id>.json                                          Megler's delivered/clicked/dismissed ack; pnsagent
 *                                                               removes both the message and the ack
 *
 * The bridge root and its subdirectories are created and owned by the pnsagent addon (pnsagent:1000_shared, mode 2770,
 * with a devuser ACL); Megler only reads and writes inside them. /accounts/1000/sysdata and
 * /accounts/1000/sysdata/pnsagent carry traverse ACLs for devuser so the player can reach it.
 * Files are written atomically (unique temporary file and rename), mode 0666: QNX checks write permission on the file
 * itself when unlinking, so both users must be able to write files the other side creates. A reader never sees half a
 * line.
 */
#include "pushbridge.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef PUSH_ROOT
#define PUSH_ROOT "/accounts/1000/sysdata/pnsagent/bridge"
#endif

static char g_storage[1100];

void player_push_bridge_begin(const char *storage)
{
    if (!storage || !storage[0]) {
        g_storage[0] = 0;
        return;
    }
    snprintf(g_storage, sizeof(g_storage), "%s", storage);
}

static bool name_ok(const char *name)
{
    const char *p;
    if (!name || !name[0] || name[0] == '.' || strlen(name) > 200) return false;
    if (!strcmp(name, ".") || !strcmp(name, "..")) return false;
    for (p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '_' || *p == '-'))
            return false;
    return true;
}

static bool dir_ok(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool write_atomic(const char *path, const char *data, size_t len)
{
    static unsigned temp_seq;
    char tmp[720], dir[700];
    const char *slash = strrchr(path, '/');
    const char *base = slash ? slash + 1 : path;
    size_t dir_len = slash ? (size_t)(slash - path) : 0;
    int fd, n, k;
    if (dir_len >= sizeof(dir) || snprintf(tmp, sizeof(tmp), "%.*s/.%s.%ld.%u.tmp", (int)dir_len, path, base, (long)getpid(),
                                            __sync_add_and_fetch(&temp_seq, 1)) >= (int)sizeof(tmp))
        return false;
    fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL, 0666);
    if (fd < 0) return false;
    if (fchmod(fd, 0666) != 0) {
        close(fd);
        unlink(tmp);
        return false;
    }
    for (n = 0; n < (int)len; n += k) {
        k = (int)write(fd, data + n, len - (size_t)n);
        if (k <= 0) {
            close(fd);
            unlink(tmp);
            return false;
        }
    }
    if (close(fd) != 0) {
        unlink(tmp);
        return false;
    }
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
    return true;
}

static bool mkdir_shared(const char *path)
{
    struct stat st;
    if (mkdir(path, 0777) == 0) chmod(path, 0777);
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool spool_folder(const char *package, char *out, size_t cap)
{
    char path[1100];
    if (!g_storage[0] || !name_ok(package) || !cap) return false;
    if (snprintf(path, sizeof(path), "%s/services", g_storage) >= (int)sizeof(path) || !mkdir_shared(path)) return false;
    if (snprintf(path, sizeof(path), "%s/services/data", g_storage) >= (int)sizeof(path) || !mkdir_shared(path)) return false;
    if (snprintf(path, sizeof(path), "%s/services/data/push", g_storage) >= (int)sizeof(path) || !mkdir_shared(path)) return false;
    if (snprintf(out, cap, "%s/services/data/push/%s", g_storage, package) >= (int)cap || !mkdir_shared(out)) return false;
    return true;
}

static char *read_file(const char *path, size_t *len_out)
{
    FILE *f = fopen(path, "rb");
    long sz;
    char *buf;
    size_t n;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        return NULL;
    }
    sz = ftell(f);
    if (sz < 0 || sz > 4 * 1024 * 1024) {
        fclose(f);
        return NULL;
    }
    rewind(f);
    buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) {
        free(buf);
        return NULL;
    }
    buf[n] = 0;
    if (len_out) *len_out = n;
    return buf;
}

static const char *skip_ws(const char *p)
{
    while (p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

static const char *skip_string(const char *p)
{
    if (!p || *p != '"') return NULL;
    p++;
    while (*p && *p != '"') {
        if (*p == '\\') {
            if (!p[1]) return NULL;
            p += 2;
        } else {
            p++;
        }
    }
    return *p == '"' ? p + 1 : NULL;
}

static const char *skip_value(const char *p)
{
    p = skip_ws(p);
    if (!p || !*p) return NULL;
    if (*p == '"') return skip_string(p);
    if (*p == '{' || *p == '[') {
        char open = *p, close = open == '{' ? '}' : ']';
        int depth = 0;
        while (*p) {
            if (*p == '"') {
                p = skip_string(p);
                if (!p) return NULL;
                continue;
            }
            if (*p == open) depth++;
            else if (*p == close && --depth == 0) return p + 1;
            p++;
        }
        return NULL;
    }
    {
        const char *start = p;
        while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        return p > start ? p : NULL;
    }
}

static const char *json_value(const char *json, const char *key)
{
    const char *p = skip_ws(json);
    size_t key_len;
    if (!p || *p != '{' || !key) return NULL;
    key_len = strlen(key);
    p++;
    for (;;) {
        const char *k, *kend, *val;
        p = skip_ws(p);
        if (!p || *p == '}') return NULL;
        if (*p != '"') return NULL;
        k = p + 1;
        kend = skip_string(p);
        if (!kend) return NULL;
        p = skip_ws(kend);
        if (!p || *p != ':') return NULL;
        val = skip_ws(p + 1);
        if (!val) return NULL;
        if ((size_t)(kend - 1 - k) == key_len && !memcmp(k, key, key_len)) return val;
        p = skip_value(val);
        if (!p) return NULL;
        p = skip_ws(p);
        if (!p) return NULL;
        if (*p == ',') {
            p++;
            continue;
        }
        return NULL;
    }
}

static int hex_digit(unsigned char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static size_t utf8_put(char *out, size_t cap, size_t n, unsigned cp)
{
    if (cp < 0x80) {
        if (n + 1 >= cap) return (size_t)-1;
        out[n++] = (char)cp;
    } else if (cp < 0x800) {
        if (n + 2 >= cap) return (size_t)-1;
        out[n++] = (char)(0xC0 | (cp >> 6));
        out[n++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        if (n + 3 >= cap) return (size_t)-1;
        out[n++] = (char)(0xE0 | (cp >> 12));
        out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[n++] = (char)(0x80 | (cp & 0x3F));
    } else {
        if (n + 4 >= cap) return (size_t)-1;
        out[n++] = (char)(0xF0 | (cp >> 18));
        out[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[n++] = (char)(0x80 | (cp & 0x3F));
    }
    return n;
}

static bool json_string(const char *json, const char *key, char *out, size_t cap)
{
    const char *p = json_value(json, key);
    size_t n = 0;
    if (!p || *p != '"' || !cap) return false;
    p++;
    while (*p && *p != '"') {
        unsigned cp;
        if (*p == '\\') {
            if (!p[1]) return false;
            p++;
            switch (*p) {
            case '"': case '\\': case '/': cp = (unsigned char)*p; p++; break;
            case 'b': cp = '\b'; p++; break;
            case 'f': cp = '\f'; p++; break;
            case 'n': cp = '\n'; p++; break;
            case 'r': cp = '\r'; p++; break;
            case 't': cp = '\t'; p++; break;
            case 'u': {
                int i, d;
                cp = 0;
                p++;
                for (i = 0; i < 4; i++) {
                    d = hex_digit((unsigned char)p[i]);
                    if (d < 0) return false;
                    cp = (cp << 4) | (unsigned)d;
                }
                p += 4;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    unsigned low = 0;
                    if (p[0] == '\\' && p[1] == 'u') {
                        for (i = 0; i < 4; i++) {
                            d = hex_digit((unsigned char)p[2 + i]);
                            if (d < 0) return false;
                            low = (low << 4) | (unsigned)d;
                        }
                        if (low >= 0xDC00 && low <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                            p += 6;
                        } else {
                            cp = 0xFFFD;
                        }
                    } else {
                        cp = 0xFFFD;
                    }
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    cp = 0xFFFD;
                }
                break;
            }
            default: return false;
            }
        } else {
            cp = (unsigned char)*p++;
        }
        n = utf8_put(out, cap, n, cp);
        if (n == (size_t)-1) return false;
    }
    if (*p != '"') return false;
    out[n] = 0;
    return true;
}

static char *json_string_dup(const char *json, const char *key)
{
    const char *p = json_value(json, key), *end;
    char *buf;
    size_t raw;
    if (!p || *p != '"') return NULL;
    end = skip_string(p);
    if (!end) return NULL;
    raw = (size_t)(end - p);
    buf = (char *)malloc(raw + 1);
    if (!buf) return NULL;
    if (!json_string(json, key, buf, raw + 1)) {
        free(buf);
        return NULL;
    }
    return buf;
}

static char *json_object_dup(const char *json, const char *key)
{
    const char *p = json_value(json, key), *end;
    char *buf;
    size_t len;
    if (!p) return NULL;
    if (*p == '"') return json_string_dup(json, key);
    if (*p != '{') return NULL;
    end = skip_value(p);
    if (!end) return NULL;
    len = (size_t)(end - p);
    buf = (char *)malloc(len + 1);
    if (!buf) return NULL;
    memcpy(buf, p, len);
    buf[len] = 0;
    return buf;
}

static bool json_bool(const char *json, const char *key, bool *out)
{
    const char *p = json_value(json, key);
    if (!p) return false;
    if (!strncmp(p, "true", 4) && !((p[4] >= 'a' && p[4] <= 'z') || (p[4] >= '0' && p[4] <= '9'))) {
        *out = true;
        return true;
    }
    if (!strncmp(p, "false", 5) && !((p[5] >= 'a' && p[5] <= 'z') || (p[5] >= '0' && p[5] <= '9'))) {
        *out = false;
        return true;
    }
    return false;
}

static long long json_long(const char *json, const char *key, long long fallback)
{
    const char *p = json_value(json, key);
    char *end;
    long long v;
    if (!p) return fallback;
    errno = 0;
    v = strtoll(p, &end, 10);
    return end == p || errno ? fallback : v;
}

static size_t json_escape(char *out, size_t cap, const char *s)
{
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)(s ? s : "");
    for (; *p; p++) {
        if (*p == '"' || *p == '\\') {
            if (n + 2 >= cap) break;
            out[n++] = '\\';
            out[n++] = (char)*p;
        } else if (*p < 0x20) {
            if (n + 6 >= cap) break;
            n += (size_t)snprintf(out + n, cap - n, "\\u%04x", *p);
        } else {
            if (n + 1 >= cap) break;
            out[n++] = (char)*p;
        }
    }
    out[n] = 0;
    return n;
}

static char *json_escape_dup(const char *s)
{
    size_t len = strlen(s ? s : "");
    char *out = (char *)malloc(len * 6 + 1);
    if (!out) return NULL;
    if (json_escape(out, len * 6 + 1, s) >= len * 6 + 1) {
        free(out);
        return NULL;
    }
    return out;
}

void player_push_state(const char *package, const char *state)
{
    char dir[600], path[700], line[256];
    int n;
    if (!name_ok(package) || !state || (strcmp(state, "start") && strcmp(state, "foreground") && strcmp(state, "background") && strcmp(state, "exit"))) return;
    snprintf(dir, sizeof(dir), "%s/state", PUSH_ROOT);
    if (!dir_ok(dir)) return;
    snprintf(path, sizeof(path), "%s/%s", dir, package);
    n = snprintf(line, sizeof(line), "state=%s\npid=%ld\nupdated=%lld\n", state, (long)getpid(), (long long)time(NULL));
    if (n > 0 && n < (int)sizeof(line)) write_atomic(path, line, (size_t)n);
}

void player_push_metadata_extra(const char *package, const char *label, const char *icon, const char *invocation, bool notifications,
                                int app_version, int target_sdk, const char *version_name)
{
    char dir[600], path[700];
    char *e_label, *e_icon, *e_inv, *e_ver, *body;
    size_t cap;
    int k;
    if (!name_ok(package)) return;
    snprintf(dir, sizeof(dir), "%s/apps", PUSH_ROOT);
    if (!dir_ok(dir)) return;
    e_label = json_escape_dup(label);
    e_icon = json_escape_dup(icon);
    e_inv = json_escape_dup(invocation);
    e_ver = json_escape_dup(version_name);
    if (!e_label || !e_icon || !e_inv || !e_ver) {
        free(e_label);
        free(e_icon);
        free(e_inv);
        free(e_ver);
        return;
    }
    cap = strlen(e_label) + strlen(e_icon) + strlen(e_inv) + strlen(e_ver) + strlen(package) + 384;
    body = (char *)malloc(cap);
    if (body) {
        k = snprintf(body, cap, "{\"package\":\"%s\",\"label\":\"%s\",\"icon\":\"%s\",\"invocation\":\"%s\",\"notifications\":%s,"
                     "\"app_version\":%d,\"target_sdk\":%d,\"app_version_name\":\"%s\",\"pid\":%ld,\"updated\":%lld}\n",
                     package, e_label, e_icon, e_inv, notifications ? "true" : "false", app_version, target_sdk, e_ver,
                     (long)getpid(), (long long)time(NULL));
        if (k > 0 && (size_t)k < cap) {
            snprintf(path, sizeof(path), "%s/%s.json", dir, package);
            write_atomic(path, body, (size_t)k);
        }
        free(body);
    }
    free(e_label);
    free(e_icon);
    free(e_inv);
    free(e_ver);
}

void player_push_metadata(const char *package, const char *label, const char *icon, const char *invocation, bool notifications)
{
    player_push_metadata_extra(package, label, icon, invocation, notifications, 0, 0, "");
}

static bool json_object_text(const char *s)
{
    const char *p = skip_ws(s);
    if (!p || *p != '{') return false;
    p = skip_value(p);
    if (!p) return false;
    return *skip_ws(p) == 0;
}

bool player_push_request(const char *package, const char *cert, const char *sender, int app_version, int target_sdk,
                         const char *info, const char *extras_json, bool delete, char *id_out, size_t id_cap)
{
    static unsigned serial;
    char id[128], dir[600], path[700];
    char *e_cert, *e_sender, *e_info, *body;
    size_t cap;
    int k;
    bool ok;
    if (!name_ok(package) || !id_out || !id_cap) return false;
    if (snprintf(id, sizeof(id), "req-%ld-%lld-%u", (long)getpid(), (long long)time(NULL), __sync_add_and_fetch(&serial, 1)) >= (int)sizeof(id)) return false;
    if (!name_ok(id)) return false;
    if (!extras_json || !extras_json[0]) extras_json = "{}";
    if (!json_object_text(extras_json)) return false;
    snprintf(dir, sizeof(dir), "%s/requests", PUSH_ROOT);
    if (!dir_ok(dir)) return false;
    if (snprintf(id_out, id_cap, "%s", id) >= (int)id_cap) return false;
    e_cert = json_escape_dup(cert);
    e_sender = json_escape_dup(sender);
    e_info = json_escape_dup(info);
    if (!e_cert || !e_sender || !e_info) {
        free(e_cert);
        free(e_sender);
        free(e_info);
        return false;
    }
    cap = strlen(extras_json) + strlen(e_cert) + strlen(e_sender) + strlen(e_info) + strlen(package) + 512;
    body = (char *)malloc(cap);
    if (!body) {
        free(e_cert);
        free(e_sender);
        free(e_info);
        return false;
    }
    k = snprintf(body, cap,
                 "{\"id\":\"%s\",\"package\":\"%s\",\"cert\":\"%s\",\"sender\":\"%s\",\"app_version\":%d,\"target_sdk\":%d,\"info\":\"%s\",\"extras\":%s,\"delete\":%s}\n",
                 id, package, e_cert, e_sender, app_version, target_sdk, e_info, extras_json, delete ? "true" : "false");
    free(e_cert);
    free(e_sender);
    free(e_info);
    if (k <= 0 || (size_t)k >= cap) {
        free(body);
        return false;
    }
    snprintf(path, sizeof(path), "%s/%s.json", dir, id);
    ok = write_atomic(path, body, (size_t)k);
    free(body);
    return ok;
}

bool player_push_response(const char *id, player_push_response_info *out)
{
    char path[700], dir[600];
    char *json;
    if (!name_ok(id) || !out) return false;
    memset(out, 0, sizeof(*out));
    snprintf(dir, sizeof(dir), "%s/responses", PUSH_ROOT);
    snprintf(path, sizeof(path), "%s/%s.json", dir, id);
    json = read_file(path, NULL);
    if (!json) return false;
    if (!json_object_text(json) || !json_value(json, "ok")) {
        free(json);
        return false;
    }
    snprintf(out->id, sizeof(out->id), "%s", id);
    json_string(json, "id", out->id, sizeof(out->id));
    json_string(json, "package", out->package, sizeof(out->package));
    json_string(json, "token", out->token, sizeof(out->token));
    json_string(json, "error", out->error, sizeof(out->error));
    json_bool(json, "ok", &out->ok);
    json_bool(json, "unregistered", &out->unregistered);
    json_bool(json, "deleted", &out->deleted);
    out->updated = json_long(json, "updated", 0);
    free(json);
    unlink(path);
    return true;
}

bool player_push_ack(const char *id, const char *package, const char *status)
{
    char dir[600], path[700], body[700];
    int k;
    if (!name_ok(id) || !name_ok(package) || !status) return false;
    if (strcmp(status, "delivered") && strcmp(status, "clicked") && strcmp(status, "dismissed")) return false;
    snprintf(dir, sizeof(dir), "%s/acks", PUSH_ROOT);
    if (!dir_ok(dir)) return false;
    snprintf(path, sizeof(path), "%s/%s.json", dir, id);
    k = snprintf(body, sizeof(body), "{\"id\":\"%s\",\"package\":\"%s\",\"status\":\"%s\",\"updated\":%lld}\n", id, package, status, (long long)time(NULL));
    if (k <= 0 || k >= (int)sizeof(body)) return false;
    return write_atomic(path, body, (size_t)k);
}

void player_push_message_free(player_push_message *message)
{
    if (!message) return;
    free(message->payload);
    free(message->raw_data_base64);
    free(message->app_data);
    free(message->json);
    memset(message, 0, sizeof(*message));
}

bool player_push_stage_message(const player_push_message *message)
{
    char folder[1200], path[1500];
    if (!message || !message->json || !name_ok(message->id) || !name_ok(message->package)) return false;
    if (!spool_folder(message->package, folder, sizeof(folder))) return false;
    if (snprintf(path, sizeof(path), "%s/m-%s", folder, message->id) >= (int)sizeof(path)) return false;
    return write_atomic(path, message->json, strlen(message->json));
}

static bool message_parse(const char *json, const char *stem, player_push_message *m)
{
    char id[128];
    memset(m, 0, sizeof(*m));
    if (!json_object_text(json)) return false;
    snprintf(id, sizeof(id), "%s", stem);
    if (json_value(json, "id") && !json_string(json, "id", id, sizeof(id))) return false;
    if (strcmp(id, stem) || !name_ok(id)) return false;
    snprintf(m->id, sizeof(m->id), "%s", id);
    if (!json_string(json, "package", m->package, sizeof(m->package)) || !name_ok(m->package)) return false;
    json_string(json, "message_id", m->message_id, sizeof(m->message_id));
    json_string(json, "persistent_id", m->persistent_id, sizeof(m->persistent_id));
    json_string(json, "from", m->from, sizeof(m->from));
    json_string(json, "category", m->category, sizeof(m->category));
    json_string(json, "token", m->token, sizeof(m->token));
    json_string(json, "state", m->state, sizeof(m->state));
    m->payload = json_string_dup(json, "payload");
    m->raw_data_base64 = json_string_dup(json, "raw_data_base64");
    m->app_data = json_object_dup(json, "app_data");
    m->sent = json_long(json, "sent", 0);
    m->ttl = json_long(json, "ttl", 0);
    m->received = json_long(json, "received", 0);
    json_bool(json, "notification", &m->notification);
    return true;
}

static bool ack_exists(const char *id)
{
    char path[700];
    struct stat st;
    snprintf(path, sizeof(path), "%s/acks/%s.json", PUSH_ROOT, id);
    return stat(path, &st) == 0;
}

char *player_push_message_json(const char *id, const char *package)
{
    char path[700];
    char *json;
    player_push_message m;
    if (!name_ok(id) || !name_ok(package)) return NULL;
    snprintf(path, sizeof(path), "%s/messages/%s.json", PUSH_ROOT, id);
    json = read_file(path, NULL);
    if (!json) return NULL;
    if (!message_parse(json, id, &m) || strcmp(m.package, package)) {
        player_push_message_free(&m);
        free(json);
        return NULL;
    }
    player_push_message_free(&m);
    return json;
}

bool player_push_stage_click(const player_push_click *click, const char *message_json)
{
    static unsigned serial;
    char folder[1200], path[1500];
    char *body;
    size_t cap, len;
    bool ok;
    if (!click || !click->json || !name_ok(click->id) || !name_ok(click->package)) return false;
    if (message_json && !json_object_text(message_json)) return false;
    if (!spool_folder(click->package, folder, sizeof(folder))) return false;
    cap = strlen(click->json) + (message_json ? strlen(message_json) : 4) + 256;
    body = (char *)malloc(cap);
    if (!body) return false;
    len = (size_t)snprintf(body, cap, "{\"kind\":\"click\",\"marker\":%s,\"message\":%s}\n", click->json, message_json ? message_json : "null");
    if (len >= cap) {
        free(body);
        return false;
    }
    if (snprintf(path, sizeof(path), "%s/c-%s-%lld-%u", folder, click->id, (long long)time(NULL), __sync_add_and_fetch(&serial, 1)) >= (int)sizeof(path)) {
        free(body);
        return false;
    }
    ok = write_atomic(path, body, len);
    free(body);
    return ok;
}

int player_push_drain(const char *package, const char *state, player_push_message_fn callback, void *user)
{
    char dir[600];
    DIR *d;
    struct dirent *e;
    int delivered = 0;
    if (!name_ok(package) || !state || !callback) return 0;
    if (strcmp(state, "foreground") && strcmp(state, "start")) return 0;
    snprintf(dir, sizeof(dir), "%s/messages", PUSH_ROOT);
    d = opendir(dir);
    if (!d) return 0;
    while ((e = readdir(d))) {
        char path[700], stem[128], pkg[200];
        size_t len;
        char *json;
        player_push_message m;
        if (e->d_name[0] == '.') continue;
        len = strlen(e->d_name);
        if (len < 6 || strcmp(e->d_name + len - 5, ".json")) continue;
        if (len - 5 >= sizeof(stem)) continue;
        memcpy(stem, e->d_name, len - 5);
        stem[len - 5] = 0;
        if (!name_ok(stem) || ack_exists(stem)) continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        json = read_file(path, NULL);
        if (!json) continue;
        if (!json_string(json, "package", pkg, sizeof(pkg)) || strcmp(pkg, package) || !message_parse(json, stem, &m)) {
            free(json);
            continue;
        }
        m.json = json;
        if (callback(user, &m) && player_push_ack(m.id, package, "delivered")) delivered++;
        player_push_message_free(&m);
    }
    closedir(d);
    return delivered;
}

static int b64_digit(unsigned char c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

static char *b64_decode(const void *data, size_t len, size_t *out_len)
{
    const unsigned char *in = (const unsigned char *)data;
    char *out;
    size_t i, n = 0;
    unsigned int val = 0;
    int bits = 0;
    if (len > ((size_t)-1 - 4) / 3 * 4) return NULL;
    out = (char *)malloc(len * 3 / 4 + 4);
    if (!out) return NULL;
    for (i = 0; i < len; i++) {
        int d;
        if (in[i] == '=' || in[i] == 0) break;
        if (in[i] == ' ' || in[i] == '\n' || in[i] == '\r' || in[i] == '\t') continue;
        d = b64_digit(in[i]);
        if (d < 0) {
            free(out);
            return NULL;
        }
        val = (val << 6) | (unsigned)d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[n++] = (char)((val >> bits) & 0xFF);
        }
    }
    out[n] = 0;
    if (out_len) *out_len = n;
    return out;
}

bool player_push_click_parse(const void *data, size_t len, player_push_click *out)
{
    const char *text = (const char *)data;
    char *raw = NULL;
    const char *json;
    bool ok = false;
    if (!data || !len || !out) return false;
    memset(out, 0, sizeof(*out));
    text = skip_ws(text);
    if (!text || !*text) return false;
    if (*text == '{') {
        raw = (char *)malloc(len + 1);
        if (!raw) return false;
        memcpy(raw, data, len);
        raw[len] = 0;
    } else {
        raw = b64_decode(data, len, NULL);
        if (!raw) return false;
        text = skip_ws(raw);
        if (!text || *text != '{') goto done;
    }
    json = raw;
    {
        char kind[32];
        if (!json_object_text(json)) goto done;
        if (!json_string(json, "kind", kind, sizeof(kind)) || strcmp(kind, "fcm")) goto done;
        if (!json_string(json, "package", out->package, sizeof(out->package)) || !name_ok(out->package)) goto done;
        if (!json_string(json, "id", out->id, sizeof(out->id)) || !name_ok(out->id)) goto done;
        if (json_value(json, "message_id") && !json_string(json, "message_id", out->message_id, sizeof(out->message_id))) goto done;
        if (json_value(json, "persistent_id") && !json_string(json, "persistent_id", out->persistent_id, sizeof(out->persistent_id))) goto done;
        if (json_value(json, "from") && !json_string(json, "from", out->from, sizeof(out->from))) goto done;
        if (json_value(json, "category") && !json_string(json, "category", out->category, sizeof(out->category))) goto done;
        out->received = json_long(json, "received", 0);
        out->json = raw;
        raw = NULL;
        ok = true;
    }
done:
    free(raw);
    if (!ok) memset(out, 0, sizeof(*out));
    return ok;
}

void player_push_click_free(player_push_click *click)
{
    if (!click) return;
    free(click->json);
    memset(click, 0, sizeof(*click));
}
