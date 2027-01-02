/*
 * Megler on BlackBerry 10: the phone's Wi-Fi for an app's WifiManager (megler_wifi_host), by BB10's Wi-Fi service
 * (wifi/wifi_service.h, the access_wifi_public permission every BAR Megler makes asks for): whether the radio is on, the
 * network the phone is connected to, what a scan hears (and with it Google's network location, which finds the phone from
 * the access points), the networks the user saved, and the radio turned on or off. Joining a network is the phone's
 * Settings' own here: BB10 lets an app add only a hotspot aggregator's profiles.
 */
#include "player.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wifi/wifi_service.h>

static int channel_mhz(int ch)
{
    if (ch <= 0) return 0;
    if (ch == 14) return 2484;
    if (ch < 14) return 2407 + 5 * ch;
    return 5000 + 5 * ch;
}

static unsigned long long bssid_of(const uint8_t *b)
{
    unsigned long long v = 0;
    int i;
    for (i = 0; i < WIFI_BSSID_ADDR_LEN; i++) v = v << 8 | b[i];
    return v;
}

static int security_of(wifi_key_management_t km, uint32_t flags)
{
    if (flags & (WIFI_NETWORK_FLAGS_WPA2_ENTERPRISE)) return MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_RSNA, MEGLER_WIFI_CIPHER_CCMP);
    if (flags & (WIFI_NETWORK_FLAGS_WPA_ENTERPRISE)) return MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_WPA, MEGLER_WIFI_CIPHER_TKIP);
    if (flags & WIFI_NETWORK_FLAGS_WPA2_PERSONAL) return MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_RSNA_PSK, MEGLER_WIFI_CIPHER_CCMP);
    if (flags & WIFI_NETWORK_FLAGS_WPA_PERSONAL) return MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_WPA_PSK, MEGLER_WIFI_CIPHER_TKIP);
    if (km == WIFI_KEY_MANAGEMENT_WEP) return MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_SHARED_KEY, MEGLER_WIFI_CIPHER_WEP);
    if (km == WIFI_KEY_MANAGEMENT_WPA) return MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_RSNA_PSK, MEGLER_WIFI_CIPHER_CCMP);
    return MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_OPEN, MEGLER_WIFI_CIPHER_NONE);
}

static int MEGLER_CB w_state(void *user, bool ask)
{
    wifi_status_t st;
    static int said = -1;
    int r;
    (void)user;
    (void)ask;
    if (wifi_get_status(&st) != WIFI_SUCCESS) r = errno == EPERM || errno == EACCES ? MEGLER_WIFI_DENIED : MEGLER_WIFI_UNKNOWN;
    else r = st == WIFI_STATUS_RADIO_OFF ? MEGLER_WIFI_OFF : MEGLER_WIFI_ON;
    if (r != said) player_log("wifi: %s", r == MEGLER_WIFI_ON ? "on" : r == MEGLER_WIFI_OFF ? "off" : r == MEGLER_WIFI_DENIED ? "not let (access_wifi_public)" : "not known");
    said = r;
    return r;
}

/* What the last scan heard; `want` set: only that access point, into out[0]. */
static int heard(megler_wifi_network *out, int max, unsigned long long want)
{
    wifi_scan_results_t *res = NULL;
    wifi_scan_report_t report;
    int n = 0, i, got = 0;
    if (wifi_get_scan_results(&res, &report, &n) != WIFI_SUCCESS || !res) return -1;
    for (i = 0; i < n && got < max; i++) {
        megler_wifi_network *w = &out[got];
        char ssid[WIFI_MAX_SSID_BUFFER_LEN];
        uint8_t b[WIFI_BSSID_ADDR_LEN];
        int freq = 0, level = 0;
        wifi_key_management_t km = WIFI_KEY_MANAGEMENT_NONE;
        uint32_t flags = 0;
        if (wifi_get_scan_result_bssid(res, i, b) != WIFI_SUCCESS) continue;
        if (want && bssid_of(b) != want) continue;
        memset(w, 0, sizeof(*w));
        w->bssid = bssid_of(b);
        memset(ssid, 0, sizeof(ssid));
        if (wifi_get_scan_result_ssid(res, i, ssid) == WIFI_SUCCESS) {
            w->ssid_size = (int)strnlen(ssid, 32);
            memcpy(w->ssid, ssid, (size_t)w->ssid_size);
        }
        wifi_get_scan_result_freq(res, i, &freq);
        wifi_get_scan_result_signal_level(res, i, &level);
        wifi_get_scan_result_flags(res, i, &km, &flags);
        w->frequency_mhz = freq;
        w->rssi_dbm = level;
        w->security = security_of(km, flags);
        w->phy = freq >= 5000 ? MEGLER_WIFI_PHY_OFDM : MEGLER_WIFI_PHY_ERP;
        w->adhoc = (flags & WIFI_NETWORK_FLAGS_ESS) ? 0 : (flags & WIFI_NETWORK_FLAGS_P2P) ? 1 : 0;
        got++;
    }
    wifi_free_scan_results(res);
    return got;
}

/*
 * A scan asked for. The library's calls (wifi_service.h) only read what the last scan heard, and one that the phone makes for
 * its connection looks for its own network: it may hold one access point of several, or none. The service takes a scan from
 * the same door the library turns the radio on by, and which stands open to an app with access_wifi_public
 * (/pps/services/wifi/restricted/control): the command wifi_set_app_scan, of four channels at the most, and
 * wifi_get_scan_results for what was heard, with the time of it. A phone whose service takes no scan (it answers with an
 * error, or not at all) is asked no more, and what its own scans hear is read as before.
 */
#ifndef WIFI_DOOR
#define WIFI_DOOR "/pps/services/wifi/restricted/control"
#endif
#define ANSWER_MAX (64 * 1024)

/*
 * A command and its answer ("res::<command>", "id::<ours>", "err::<errno>" or "dat:json:<...>"): the answer's data at the start
 * of `out`; -1 with why in `out` when it is an error's, or none came in two seconds.
 */
static int door(const char *command, const char *data, char *out, size_t cap)
{
    char ask[400], mark[80];
    int fd, i, n;
    static unsigned count;
    out[0] = 0;
    fd = open(WIFI_DOOR, O_RDWR);
    if (fd < 0) {
        snprintf(out, cap, "%s", strerror(errno));
        return -1;
    }
    snprintf(mark, sizeof(mark), "megler-%d-%u", (int)getpid(), ++count);
    n = snprintf(ask, sizeof(ask), "msg::%s\nid::%s\n%s%s%s", command, mark, data ? "dat:json:" : "", data ? data : "", data ? "\n" : "");
    if (write(fd, ask, (size_t)n) != n) {
        snprintf(out, cap, "%s", strerror(errno));
        close(fd);
        return -1;
    }
    for (i = 0; i < 40; i++) {
        const ssize_t got = read(fd, out, cap - 1);
        char *at;
        out[got > 0 ? got : 0] = 0;
        if (got > 0 && strstr(out, "res::") && strstr(out, mark)) {
            close(fd);
            at = strstr(out, "\nerr::");
            if (at && atoi(at + 6)) {
                at[1 + strcspn(at + 1, "\n")] = 0;
                memmove(out, at + 1, strlen(at + 1) + 1);
                return -1;
            }
            at = strstr(out, "\ndat:json:");
            if (at) memmove(out, at + 10, strlen(at + 10) + 1);
            else out[0] = 0;
            return 0;
        }
        usleep(50000);
    }
    close(fd);
    snprintf(out, cap, "no answer");
    return -1;
}

/* The value of a JSON object's member as text, a string's or a number's: from `at` to `end`, the object's; false where there is none. */
static bool member(const char *at, const char *end, const char *name, char *out, size_t cap)
{
    const size_t len = strlen(name);
    size_t n = 0;
    int deep = 0;
    bool in = false;
    out[0] = 0;
    for (; at < end; at++) {
        if (in) {
            if (*at == '\\') at++;
            else if (*at == '"') in = false;
            continue;
        }
        if (*at == '{' || *at == '[') deep++;
        else if (*at == '}' || *at == ']') deep--;
        else if (*at == '"') {
            if (deep == 1 && (size_t)(end - at) > len + 3 && !strncmp(at + 1, name, len) && at[len + 1] == '"' && at[len + 2] == ':') {
                at += len + 3;
                if (*at == '"') {
                    for (at++; at < end && *at != '"'; at++) {
                        char c = *at;
                        if (c == '\\' && at + 1 < end) {
                            c = *++at;
                            if (c == 'n') c = '\n';
                            else if (c == 't') c = '\t';
                            else if (c == 'u' && at + 4 < end) {        /* (a control's octet, as the service writes one) */
                                char hex[5] = { at[1], at[2], at[3], at[4], 0 };
                                c = (char)strtol(hex, NULL, 16);
                                at += 4;
                            }
                        }
                        if (n + 1 < cap) out[n++] = c;
                    }
                } else if (*at == '[') {                                /* (a list of words: as they stand) */
                    for (; at < end && n + 1 < cap; at++) {
                        out[n++] = *at;
                        if (*at == ']') break;
                    }
                } else {
                    for (; at < end && *at != ',' && *at != '}' && n + 1 < cap; at++) out[n++] = *at;
                }
                out[n] = 0;
                return true;
            }
            in = true;
        }
    }
    return false;
}

/* The networks of an answer: {"scan_results_timestamp":"...","scan_results":[{"bssid":"..","frequency":"2437","signal_level":"-55","flags":["WPA2-PSK-CCMP","ESS"],"ssid":".."},..]} */
static int networks_in(const char *json, megler_wifi_network *out, int max)
{
    const char *at = strstr(json, "\"scan_results\":[");
    int got = 0;
    if (!at) return 0;
    at += 16;
    while (got < max && (at = strchr(at, '{'))) {
        const char *end = at;
        char v[256], ssid[40];
        unsigned b[6];
        int i, deep = 0;
        bool in = false;
        megler_wifi_network *w = &out[got];
        for (; *end; end++) {
            if (in) {
                if (*end == '\\' && end[1]) end++;
                else if (*end == '"') in = false;
            } else if (*end == '"') in = true;
            else if (*end == '{') deep++;
            else if (*end == '}' && --deep == 0) break;
        }
        if (!*end) break;
        end++;
        if (member(at, end, "bssid", v, sizeof(v)) && sscanf(v, "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2], &b[3], &b[4], &b[5]) == 6) {
            memset(w, 0, sizeof(*w));
            for (i = 0; i < 6; i++) w->bssid = w->bssid << 8 | (b[i] & 255);
            if (member(at, end, "ssid", ssid, sizeof(ssid))) {
                w->ssid_size = (int)strnlen(ssid, 32);
                memcpy(w->ssid, ssid, (size_t)w->ssid_size);
            }
            if (member(at, end, "frequency", v, sizeof(v))) w->frequency_mhz = atoi(v);
            if (member(at, end, "signal_level", v, sizeof(v))) w->rssi_dbm = atoi(v);
            member(at, end, "flags", v, sizeof(v));
            if (strstr(v, "WPA2-EAP")) w->security = MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_RSNA, MEGLER_WIFI_CIPHER_CCMP);
            else if (strstr(v, "WPA-EAP")) w->security = MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_WPA, MEGLER_WIFI_CIPHER_TKIP);
            else if (strstr(v, "WPA2-PSK")) w->security = MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_RSNA_PSK, MEGLER_WIFI_CIPHER_CCMP);
            else if (strstr(v, "WPA-PSK")) w->security = MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_WPA_PSK, MEGLER_WIFI_CIPHER_TKIP);
            else if (strstr(v, "WEP")) w->security = MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_SHARED_KEY, MEGLER_WIFI_CIPHER_WEP);
            else w->security = MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_OPEN, MEGLER_WIFI_CIPHER_NONE);
            w->phy = w->frequency_mhz >= 5000 ? MEGLER_WIFI_PHY_OFDM : MEGLER_WIFI_PHY_ERP;
            w->adhoc = !strstr(v, "ESS") && strstr(v, "P2P") ? 1 : 0;
            got++;
        }
        at = end;
    }
    return got;
}

/*
 * What was heard is kept two minutes, each access point as it was heard last, as Android's scan results are what recent
 * scans heard: a scan of ours is of four channels, and the phone's own may hold one network.
 */
#define KEPT_MAX 64
#define KEPT_NS (120LL * 1000000000LL)
static megler_wifi_network g_kept[KEPT_MAX];
static long long g_kept_at[KEPT_MAX];
static int g_kept_n;

static void keep(const megler_wifi_network *heard, int n, long long t)
{
    int i, j;
    for (i = 0; i < n; i++) {
        for (j = 0; j < g_kept_n; j++)
            if (g_kept[j].bssid == heard[i].bssid) break;
        if (j == g_kept_n) {
            if (g_kept_n < KEPT_MAX) g_kept_n++;
            else {
                int oldest = 0;
                for (j = 1; j < KEPT_MAX; j++)
                    if (g_kept_at[j] < g_kept_at[oldest]) oldest = j;
                j = oldest;
            }
        }
        g_kept[j] = heard[i];
        g_kept_at[j] = t;
    }
}

static long long time_ns_now(void)
{
    struct timespec now;
    clock_gettime(CLOCK_REALTIME, &now);
    return (long long)now.tv_sec * 1000000000LL + now.tv_nsec;
}

/*
 * A scan of the next channels, waited for and kept: false where the service takes none. The channels most networks are on
 * come with every scan the app asks for, the others by turns (an access point is heard on the channels beside its own too).
 */
static int g_scans_taken = 1;                   /* 0: this phone's service takes none */

static bool scan_channels(const char *channels, char *answer, megler_wifi_network *nets)
{
    char data[100], before[40], after[40];
    int i;
    before[0] = 0;
    if (door("wifi_get_scan_results", NULL, answer, ANSWER_MAX) == 0) member(answer, answer + strlen(answer), "scan_results_timestamp", before, sizeof(before));
    snprintf(data, sizeof(data), "{\"type\":\"active\",\"channels\":[%s]}", channels);
    if (door("wifi_set_app_scan", data, answer, ANSWER_MAX) != 0) {
        player_log("wifi: the service takes no scan of the channels %s: %.120s", channels, answer);
        return false;
    }
    for (i = 0; i < 12; i++) {
        usleep(200000);
        if (door("wifi_get_scan_results", NULL, answer, ANSWER_MAX) != 0) return true;
        after[0] = 0;
        member(answer, answer + strlen(answer), "scan_results_timestamp", after, sizeof(after));
        if (after[0] && strcmp(before, after)) break;
    }
    keep(nets, networks_in(answer, nets, KEPT_MAX), time_ns_now());
    return true;
}

static int MEGLER_CB w_scan(void *user, megler_wifi_network *out, int max, long long *time_ns)
{
    static const char *const by_turns[] = { "36,40,44,48", "3,8,9,4", "149,153,157,161", "2,5,7,10" };
    static int turn;
    megler_wifi_network now_heard[KEPT_MAX];
    int n, j, got = 0;
    long long t;
    if (w_state(user, false) != MEGLER_WIFI_ON) return -1;
    if (g_scans_taken > 0) {
        char *answer = (char *)malloc(ANSWER_MAX);
        if (answer) {
            if (scan_channels("1,6,11", answer, now_heard)) {
                g_scans_taken = 2;
                scan_channels(by_turns[turn++ % 4], answer, now_heard);     /* (a country may not have them: then it is the first alone) */
            } else if (g_scans_taken < 2) g_scans_taken = 0;                /* (one that took a scan before is only busy now) */
            free(answer);
        }
    }
    n = heard(now_heard, KEPT_MAX, 0);
    t = time_ns_now();
    keep(now_heard, n, t);
    for (j = 0; j < g_kept_n && got < max; j++)
        if (t - g_kept_at[j] <= KEPT_NS) out[got++] = g_kept[j];
    if (time_ns) *time_ns = t;
    return n < 0 && !got ? -1 : got;
}

static bool MEGLER_CB w_connection(void *user, megler_wifi_network *out, bool located)
{
    wifi_station_connection_state_t st;
    char ssid[WIFI_MAX_SSID_BUFFER_LEN];
    uint8_t b[WIFI_BSSID_ADDR_LEN];
    int ch = 0;
    megler_wifi_network seen;
    (void)user;
    (void)located;                      /* (nothing here asks the user for the location) */
    if (wifi_station_connection_get_state(&st) != WIFI_SUCCESS || st != WIFI_STATION_CONNECTED) return false;
    memset(out, 0, sizeof(*out));
    memset(ssid, 0, sizeof(ssid));
    if (wifi_station_connection_get_ssid(ssid) == WIFI_SUCCESS) {
        out->ssid_size = (int)strnlen(ssid, 32);
        memcpy(out->ssid, ssid, (size_t)out->ssid_size);
    }
    if (wifi_station_connection_get_bssid(b) == WIFI_SUCCESS) out->bssid = bssid_of(b);
    if (wifi_station_connection_get_channel(&ch) == WIFI_SUCCESS) out->frequency_mhz = channel_mhz(ch);
    out->rssi_dbm = -60;
    out->security = MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_RSNA_PSK, MEGLER_WIFI_CIPHER_CCMP);
    out->phy = out->frequency_mhz >= 5000 ? MEGLER_WIFI_PHY_OFDM : MEGLER_WIFI_PHY_ERP;
    if (out->bssid && heard(&seen, 1, out->bssid) == 1) {
        out->rssi_dbm = seen.rssi_dbm;
        out->security = seen.security;
        if (!out->frequency_mhz) out->frequency_mhz = seen.frequency_mhz;
    }
    return true;
}

static bool MEGLER_CB w_power(void *user, bool on)
{
    (void)user;
    player_log("wifi: the app turns the radio %s", on ? "on" : "off");
    return wifi_set_sta_power(on) == WIFI_SUCCESS;
}

static int MEGLER_CB w_known(void *user, char *out, int size)
{
    wifi_user_profile_list_t *p = NULL;
    int n = 0, i, used = 0;
    (void)user;
    if (size > 0) out[0] = 0;
    if (wifi_get_user_profiles(&p, &n) != WIFI_SUCCESS || !p) return -1;
    for (i = 0; i < n; i++) {
        char ssid[WIFI_MAX_SSID_BUFFER_LEN];
        wifi_security_type_t sec = WIFI_SECURITY_TYPE_OPEN;
        const char *kind;
        int w;
        memset(ssid, 0, sizeof(ssid));
        if (wifi_get_user_profile_ssid(p, i, ssid) != WIFI_SUCCESS) continue;
        wifi_get_user_profile_security(p, i, &sec);
        kind = sec == WIFI_SECURITY_TYPE_OPEN ? "open" : sec == WIFI_SECURITY_TYPE_WEP ? "wep" : sec == WIFI_SECURITY_TYPE_PSK ? "psk" : "eap";
        w = snprintf(out + used, size > used ? (size_t)(size - used) : 0, "%s\t%s\n", kind, ssid);
        if (w < 0 || used + w >= size) break;
        used += w;
    }
    wifi_free_user_profiles(&p);
    return n;
}

megler_wifi_host player_wifi_host(void)
{
    megler_wifi_host h;
    memset(&h, 0, sizeof(h));
    h.state = w_state;
    h.scan = w_scan;
    h.connection = w_connection;
    h.power = w_power;
    h.known = w_known;
    return h;
}
