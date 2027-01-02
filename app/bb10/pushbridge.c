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
 * The bridge root lives in the stock pnsagent sysdata directory; the pnsagent addon creates and owns it
 * (pnsagent:1000_shared, mode 2770) with a devuser ACL on the bridge and its subdirectories. /accounts/1000/sysdata and
 * /accounts/1000/sysdata/pnsagent carry traverse ACLs for devuser so the player can reach it.
 * Files are written atomically (temporary and rename), mode 0666: QNX checks write permission on the file itself when
 * unlinking, so both users must be able to write files the other side creates. A reader never sees half a line.
 */
#include "pushbridge.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#ifndef PUSH_ROOT
#define PUSH_ROOT "/accounts/1000/sysdata/pnsagent/bridge"
#endif

static bool name_ok(const char *name)
{
    const char *p;
    if (!name || !name[0] || strlen(name) > 200) return false;
    for (p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '.' || *p == '_' || *p == '-'))
            return false;
    return true;
}

static void ensure_dirs(const char *path)
{
    char buf[600];
    size_t n = strlen(path), i;
    if (n >= sizeof(buf)) return;
    memcpy(buf, path, n + 1);
    for (i = 1; i <= n; i++) {
        if (buf[i] == '/' || buf[i] == 0) {
            char saved = buf[i];
            buf[i] = 0;
            if (mkdir(buf, 0777) == 0) {
                chmod(buf, 0777);
            } else if (errno != EEXIST) {
                /* (a parent that cannot be made: the write below fails and says so) */
            }
            buf[i] = saved;
        }
    }
}

static bool write_atomic(const char *path, const char *data, size_t len)
{
    char tmp[700];
    FILE *f;
    if (snprintf(tmp, sizeof(tmp), "%s.new", path) >= (int)sizeof(tmp)) return false;
    f = fopen(tmp, "wb");
    if (!f) return false;
    if (fwrite(data, 1, len, f) != len) {
        fclose(f);
        unlink(tmp);
        return false;
    }
    if (fclose(f) != 0) {
        unlink(tmp);
        return false;
    }
    chmod(tmp, 0666);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return false;
    }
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

static const char *json_value(const char *json, const char *key)
{
    char pattern[160];
    const char *p;
    if (!json || !key || snprintf(pattern, sizeof(pattern), "\"%s\"", key) >= (int)sizeof(pattern)) return NULL;
    p = strstr(json, pattern);
    while (p) {
        const char *q = p + strlen(pattern);
        while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
        if (*q == ':') {
            q++;
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
            return q;
        }
        p = strstr(p + 1, pattern);
    }
    return NULL;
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
        if (n + 1 < cap) out[n++] = (char)cp;
    } else if (cp < 0x800) {
        if (n + 2 < cap) {
            out[n++] = (char)(0xC0 | (cp >> 6));
            out[n++] = (char)(0x80 | (cp & 0x3F));
        }
    } else if (cp < 0x10000) {
        if (n + 3 < cap) {
            out[n++] = (char)(0xE0 | (cp >> 12));
            out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (cp & 0x3F));
        }
    } else {
        if (n + 4 < cap) {
            out[n++] = (char)(0xF0 | (cp >> 18));
            out[n++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[n++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[n++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    return n;
}

static bool json_string(const char *json, const char *key, char *out, size_t cap)
{
    const char *p = json_value(json, key);
    size_t n = 0;
    if (!p || *p != '"') return false;
    p++;
    while (*p && *p != '"') {
        unsigned cp;
        if (*p == '\\') {
            p++;
            switch (*p) {
            case '"': case '\\': case '/': cp = (unsigned char)*p; p++; break;
            case 'b': cp = '\b'; p++; break;
            case 'f': cp = '\f'; p++; break;
            case 'n': cp = '\n'; p++; break;
            case 'r': cp = '\r'; p++; break;
            case 't': cp = '\t'; p++; break;
            case 'u': {
                int i;
                cp = 0;
                p++;
                for (i = 0; i < 4; i++) {
                    int d = hex_digit((unsigned char)p[i]);
                    if (d < 0) break;
                    cp = (cp << 4) | (unsigned)d;
                }
                p += i;
                if (cp >= 0xD800 && cp <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
                    int j, d;
                    unsigned low = 0;
                    for (j = 0; j < 4; j++) {
                        d = hex_digit((unsigned char)p[2 + j]);
                        if (d < 0) break;
                        low = (low << 4) | (unsigned)d;
                    }
                    if (j == 4 && low >= 0xDC00 && low <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                        p += 6;
                    }
                }
                break;
            }
            default: cp = (unsigned char)*p; p++; break;
            }
        } else {
            cp = (unsigned char)*p++;
        }
        n = utf8_put(out, cap, n, cp);
    }
    if (*p != '"') return false;
    if (n >= cap) n = cap ? cap - 1 : 0;
    out[n] = 0;
    return true;
}

static char *json_string_dup(const char *json, const char *key)
{
    const char *p = json_value(json, key);
    const char *start;
    size_t len;
    char *buf;
    if (!p || *p != '"') return NULL;
    start = p;
    p++;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p += 2;
        else p++;
    }
    if (*p != '"') return NULL;
    len = (size_t)(p - start) + 1;
    buf = (char *)malloc(len + 1);
    if (!buf) return NULL;
    if (!json_string(json, key, buf, len + 1)) {
        free(buf);
        return NULL;
    }
    return buf;
}

static char *json_object_dup(const char *json, const char *key)
{
    const char *p = json_value(json, key);
    const char *start;
    int depth = 0, in_string = 0, escape = 0;
    size_t len;
    char *buf;
    if (!p) return NULL;
    if (*p == '"') return json_string_dup(json, key);
    if (*p != '{') return NULL;
    start = p;
    for (; *p; p++) {
        if (in_string) {
            if (escape) escape = 0;
            else if (*p == '\\') escape = 1;
            else if (*p == '"') in_string = 0;
        } else if (*p == '"') {
            in_string = 1;
        } else if (*p == '{') {
            depth++;
        } else if (*p == '}') {
            if (--depth == 0) {
                p++;
                break;
            }
        }
    }
    if (depth != 0) return NULL;
    len = (size_t)(p - start);
    buf = (char *)malloc(len + 1);
    if (!buf) return NULL;
    memcpy(buf, start, len);
    buf[len] = 0;
    return buf;
}

static bool json_bool(const char *json, const char *key, bool *out)
{
    const char *p = json_value(json, key);
    if (!p) return false;
    if (!strncmp(p, "true", 4)) {
        *out = true;
        return true;
    }
    if (!strncmp(p, "false", 5)) {
        *out = false;
        return true;
    }
    return false;
}

static long json_long(const char *json, const char *key, long fallback)
{
    const char *p = json_value(json, key);
    char *end;
    long v;
    if (!p) return fallback;
    v = strtol(p, &end, 10);
    return end == p ? fallback : v;
}

void player_push_state(const char *package, const char *state)
{
    char dir[600], path[700], line[256];
    int n;
    if (!name_ok(package) || !state || !state[0]) return;
    snprintf(dir, sizeof(dir), "%s/state", PUSH_ROOT);
    ensure_dirs(dir);
    snprintf(path, sizeof(path), "%s/%s", dir, package);
    n = snprintf(line, sizeof(line), "state=%s\npid=%ld\nupdated=%ld\n", state, (long)getpid(), (long)time(NULL));
    if (n > 0 && n < (int)sizeof(line)) write_atomic(path, line, (size_t)n);
}

void player_push_metadata(const char *package, const char *label, const char *icon, const char *invocation, bool notifications)
{
    char dir[600], path[700], body[2048], e_label[512], e_icon[1200], e_inv[300];
    size_t n;
    int k;
    if (!name_ok(package)) return;
    snprintf(dir, sizeof(dir), "%s/apps", PUSH_ROOT);
    ensure_dirs(dir);
    snprintf(path, sizeof(path), "%s/%s.json", dir, package);
    json_escape(e_label, sizeof(e_label), label);
    json_escape(e_icon, sizeof(e_icon), icon);
    json_escape(e_inv, sizeof(e_inv), invocation);
    k = snprintf(body, sizeof(body),
                 "{\"package\":\"%s\",\"label\":\"%s\",\"icon\":\"%s\",\"invocation\":\"%s\",\"notifications\":%s,\"pid\":%ld,\"updated\":%ld}\n",
                 package, e_label, e_icon, e_inv, notifications ? "true" : "false", (long)getpid(), (long)time(NULL));
    if (k <= 0 || k >= (int)sizeof(body)) return;
    n = (size_t)k;
    write_atomic(path, body, n);
}

bool player_push_request(const char *package, const char *cert, const char *sender, int app_version, int target_sdk,
                         const char *info, const char *extras_json, bool delete, char *id_out, size_t id_cap)
{
    static unsigned serial;
    char id[128], dir[600], path[700], e_cert[256], e_sender[256], e_info[512];
    char *body;
    size_t cap, n;
    int k;
    bool ok;
    if (!name_ok(package) || !id_out || id_cap == 0) return false;
    snprintf(id, sizeof(id), "req-%ld-%ld-%u", (long)getpid(), (long)time(NULL), ++serial);
    if (!name_ok(id)) return false;
    snprintf(id_out, id_cap, "%s", id);
    snprintf(dir, sizeof(dir), "%s/requests", PUSH_ROOT);
    ensure_dirs(dir);
    snprintf(path, sizeof(path), "%s/%s.json", dir, id);
    json_escape(e_cert, sizeof(e_cert), cert);
    json_escape(e_sender, sizeof(e_sender), sender);
    json_escape(e_info, sizeof(e_info), info);
    if (!extras_json || !extras_json[0]) extras_json = "{}";
    cap = strlen(extras_json) + 2048;
    body = (char *)malloc(cap);
    if (!body) return false;
    k = snprintf(body, cap,
                 "{\"id\":\"%s\",\"package\":\"%s\",\"cert\":\"%s\",\"sender\":\"%s\",\"app_version\":%d,\"target_sdk\":%d,\"info\":\"%s\",\"extras\":%s,\"delete\":%s}\n",
                 id, package, e_cert, e_sender, app_version, target_sdk, e_info, extras_json, delete ? "true" : "false");
    if (k <= 0 || (size_t)k >= cap) {
        free(body);
        return false;
    }
    n = (size_t)k;
    ok = write_atomic(path, body, n);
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
    if (!name_ok(id) || !name_ok(package) || !status || !status[0]) return false;
    snprintf(dir, sizeof(dir), "%s/acks", PUSH_ROOT);
    ensure_dirs(dir);
    snprintf(path, sizeof(path), "%s/%s.json", dir, id);
    k = snprintf(body, sizeof(body), "{\"id\":\"%s\",\"package\":\"%s\",\"status\":\"%s\",\"updated\":%ld}\n", id, package, status, (long)time(NULL));
    if (k <= 0 || k >= (int)sizeof(body)) return false;
    return write_atomic(path, body, (size_t)k);
}

void player_push_message_free(player_push_message *message)
{
    if (!message) return;
    free(message->payload);
    free(message->raw_data_base64);
    free(message->app_data);
    memset(message, 0, sizeof(*message));
}

static bool message_parse(const char *json, const char *stem, player_push_message *m)
{
    memset(m, 0, sizeof(*m));
    snprintf(m->id, sizeof(m->id), "%s", stem);
    json_string(json, "id", m->id, sizeof(m->id));
    if (!name_ok(m->id)) return false;
    json_string(json, "message_id", m->message_id, sizeof(m->message_id));
    json_string(json, "persistent_id", m->persistent_id, sizeof(m->persistent_id));
    json_string(json, "package", m->package, sizeof(m->package));
    json_string(json, "from", m->from, sizeof(m->from));
    json_string(json, "category", m->category, sizeof(m->category));
    json_string(json, "token", m->token, sizeof(m->token));
    m->payload = json_string_dup(json, "payload");
    m->raw_data_base64 = json_string_dup(json, "raw_data_base64");
    m->app_data = json_object_dup(json, "app_data");
    m->sent = json_long(json, "sent", 0);
    m->ttl = json_long(json, "ttl", 0);
    m->received = json_long(json, "received", 0);
    json_bool(json, "notification", &m->notification);
    return true;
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
        if (!name_ok(stem)) continue;
        snprintf(path, sizeof(path), "%s/%s", dir, e->d_name);
        json = read_file(path, NULL);
        if (!json) continue;
        if (!json_string(json, "package", pkg, sizeof(pkg)) || strcmp(pkg, package) || !message_parse(json, stem, &m)) {
            free(json);
            continue;
        }
        free(json);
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
    int val = 0, bits = 0;
    out = (char *)malloc(len * 3 / 4 + 4);
    if (!out) return NULL;
    for (i = 0; i < len; i++) {
        int d;
        if (in[i] == '=') break;
        if (in[i] == ' ' || in[i] == '\n' || in[i] == '\r' || in[i] == '\t') continue;
        d = b64_digit(in[i]);
        if (d < 0) {
            free(out);
            return NULL;
        }
        val = (val << 6) | d;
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

bool player_push_click(const void *data, size_t len, char *package, size_t package_cap, char *id, size_t id_cap)
{
    const char *text = (const char *)data;
    const char *start;
    char *decoded = NULL;
    char kind[32];
    bool ok;
    if (!data || !len || !package || !package_cap || !id || !id_cap) return false;
    package[0] = 0;
    id[0] = 0;
    while (len && (*text == ' ' || *text == '\n' || *text == '\r' || *text == '\t')) {
        text++;
        len--;
    }
    if (!len) return false;
    if (*text == '{') {
        start = text;
    } else {
        decoded = b64_decode(data, len, NULL);
        if (!decoded) return false;
        start = decoded;
    }
    if (!json_string(start, "kind", kind, sizeof(kind)) || strcmp(kind, "fcm")) {
        free(decoded);
        return false;
    }
    ok = json_string(start, "package", package, package_cap) && json_string(start, "id", id, id_cap) && name_ok(package) && name_ok(id);
    free(decoded);
    return ok;
}
