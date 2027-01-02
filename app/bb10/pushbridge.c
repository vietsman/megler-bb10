/*
 * The Megler side of the mgcagent bridge, kept in account system data rather than user-visible shared storage:
 *
 *   /accounts/1000/sysdata/pnsagent/bridge/state/<package>   the app's last state: start, foreground, background or exit,
 *                                                        its pid and time
 *   /accounts/1000/sysdata/pnsagent/bridge/apps/<package>.json  what mgcagent needs to notify or wake the app while it
 *                                                           is closed: package, label, icon path, invoke target
 *                                                           (megler.<package>.open) and whether notifications are allowed
 *
 * The bridge root lives in the stock pnsagent sysdata directory; the mgcagent addon creates and owns it
 * (pnsagent:1000_shared, mode 2770) with a devuser ACL on the bridge and its subdirectories. /accounts/1000/sysdata and
 * /accounts/1000/sysdata/pnsagent carry traverse ACLs for devuser so the player can reach it.
 * Files are written atomically (temporary and rename), mode 0666: QNX checks write permission on the file itself when
 * unlinking, so both users must be able to write files the other side creates. A reader never sees half a line.
 */
#include "pushbridge.h"
#include "player.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define PUSH_ROOT "/accounts/1000/sysdata/pnsagent/bridge"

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
