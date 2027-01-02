/*
 * The phone's Wi-Fi for an app (app/bb10/wifi.c) tried on a PC, with a stand-in for BlackBerry 10's Wi-Fi service: a scan asked
 * for by its door for apps, what it heard read out of its JSON, and a phone whose service takes none.
 *
 *     gcc -std=gnu11 -Wall -Itools/pc -Iapp/bb10 -Icore/include -o /tmp/test-wifi tools/test-wifi.c -lpthread && /tmp/test-wifi
 */
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static int door_open(const char *path, int flags);
static int door_close(int fd);
static ssize_t door_read(int fd, void *b, size_t n);
static ssize_t door_write(int fd, const void *b, size_t n);
static int door_sleep(unsigned us);
static long long g_clock_ns = 1767225600000000000LL;
static int door_clock(int which, struct timespec *t)
{
    (void)which;
    t->tv_sec = g_clock_ns / 1000000000LL;
    t->tv_nsec = g_clock_ns % 1000000000LL;
    return 0;
}
#define open door_open
#define close door_close
#define read door_read
#define write door_write
#define usleep door_sleep
#define clock_gettime door_clock
#include "../app/bb10/wifi.c"
#undef open
#undef close
#undef read
#undef write
#undef usleep
#undef clock_gettime

static int g_checks, g_failed, g_lines;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); } } while (0)
void player_log(const char *fmt, ...) { va_list ap; va_start(ap, fmt); printf("    "); vprintf(fmt, ap); printf("\n"); va_end(ap); g_lines++; }

/* The service: networks on channels, those of a scan heard a while after it is asked for. */
static struct { const char *json; int mhz; } g_air[8];
static int g_air_n, g_scans, g_no_door, g_err, g_silent, g_opened, g_library_n;
static char g_answer[8000], g_id[80], g_channels[80], g_asked[200];
static long long g_due, g_stamp = 1000;
static bool g_heard[8];
static int mhz_of(int ch) { return ch > 14 ? 5000 + 5 * ch : 2407 + 5 * ch; }
static int door_open(const char *path, int flags) { CHECK(!strcmp(path, "/pps/services/wifi/restricted/control") && flags == O_RDWR); if (g_no_door) { errno = EACCES; return -1; } g_opened++; g_answer[0] = 0; return 77; }
static int door_close(int fd) { CHECK(fd == 77); g_opened--; return 0; }
static int door_sleep(unsigned us) { g_clock_ns += us * 1000LL; return 0; }
static void settle(void)
{
    char *p;
    int i, j, ch[4] = { 0, 0, 0, 0 };
    if (!g_due || g_clock_ns < g_due) return;
    g_due = 0;
    g_stamp++;
    p = strchr(g_channels, '[');
    sscanf(p, "[%d,%d,%d,%d", &ch[0], &ch[1], &ch[2], &ch[3]);
    for (i = 0; i < g_air_n; i++)
        for (j = 0, g_heard[i] = false; j < 4; j++) if (ch[j] && g_air[i].mhz == mhz_of(ch[j])) g_heard[i] = true;
}
static ssize_t door_write(int fd, const void *b, size_t n)
{
    char m[500], cmd[80];
    const char *dat;
    (void)fd;
    snprintf(m, sizeof(m), "%.*s", (int)n, (const char *)b);
    CHECK(sscanf(m, "msg::%79[^\n]\nid::%79[^\n]\n", cmd, g_id) == 2 && m[n - 1] == '\n');
    settle();
    if (g_silent) return (ssize_t)n;
    if (!strcmp(cmd, "wifi_set_app_scan")) {
        dat = strstr(m, "dat:json:");
        CHECK(dat != NULL);
        snprintf(g_asked, sizeof(g_asked), "%s", dat + 9);
        if (g_err) snprintf(g_answer, sizeof(g_answer), "@control.12\nres::%s\nid::%s\nerr::%d\n", cmd, g_id, g_err);
        else {
            g_scans++;
            snprintf(g_channels, sizeof(g_channels), "%s", strstr(dat, "\"channels\":"));
            g_due = g_clock_ns + 450000000LL;
            snprintf(g_answer, sizeof(g_answer), "@control.12\nres::%s\nid::%s\ndat:json:{\"type\":\"active\"}\n", cmd, g_id);
        }
    } else {
        int i, k = 0;
        size_t at;
        CHECK(!strcmp(cmd, "wifi_get_scan_results"));
        at = (size_t)snprintf(g_answer, sizeof(g_answer), "@control.12\nres::%s\nid::%s\ndat:json:{\"scan_results_timestamp\":\"%lld\",\"scan_results\":[", cmd, g_id, g_stamp);
        for (i = 0; i < g_air_n; i++)
            if (g_heard[i]) at += (size_t)snprintf(g_answer + at, sizeof(g_answer) - at, "%s%s", k++ ? "," : "", g_air[i].json);
        snprintf(g_answer + at, sizeof(g_answer) - at, "]}\n");
    }
    return (ssize_t)n;
}
static ssize_t door_read(int fd, void *b, size_t n)
{
    size_t l = strlen(g_answer);
    (void)fd;
    if (l > n) l = n;
    memcpy(b, g_answer, l);
    g_answer[0] = 0;
    return (ssize_t)l;
}

/* The library's: one network of the phone's own scan. */
static wifi_status_t g_radio = WIFI_STATUS_RADIO_ON;
wifi_result_t wifi_get_status(wifi_status_t *st) { *st = g_radio; return WIFI_SUCCESS; }
wifi_result_t wifi_get_scan_results(wifi_scan_results_t **res, wifi_scan_report_t *r, int *n) { *res = (wifi_scan_results_t *)&g_library_n; *r = WIFI_SCAN_REPORT_CONNECTION; *n = g_library_n; return WIFI_SUCCESS; }
wifi_result_t wifi_free_scan_results(wifi_scan_results_t *r) { (void)r; return WIFI_SUCCESS; }
wifi_result_t wifi_get_scan_result_ssid(wifi_scan_results_t *r, int i, char *s) { (void)r; (void)i; strcpy(s, "own"); return WIFI_SUCCESS; }
wifi_result_t wifi_get_scan_result_bssid(wifi_scan_results_t *r, int i, uint8_t *b) { (void)r; memset(b, 0, 6); b[0] = 2; b[5] = (uint8_t)(0xa0 + i); return WIFI_SUCCESS; }
wifi_result_t wifi_get_scan_result_freq(wifi_scan_results_t *r, int i, int *f) { (void)r; (void)i; *f = 2412; return WIFI_SUCCESS; }
wifi_result_t wifi_get_scan_result_signal_level(wifi_scan_results_t *r, int i, int *l) { (void)r; (void)i; *l = -40; return WIFI_SUCCESS; }
wifi_result_t wifi_get_scan_result_flags(wifi_scan_results_t *r, int i, wifi_key_management_t *k, uint32_t *f) { (void)r; (void)i; *k = WIFI_KEY_MANAGEMENT_WPA; *f = WIFI_NETWORK_FLAGS_ESS | WIFI_NETWORK_FLAGS_WPA2_PERSONAL; return WIFI_SUCCESS; }
wifi_result_t wifi_station_connection_get_state(wifi_station_connection_state_t *st) { *st = WIFI_STATION_DISCONNECTED; return WIFI_SUCCESS; }
wifi_result_t wifi_station_connection_get_ssid(char *s) { s[0] = 0; return WIFI_FAILURE; }
wifi_result_t wifi_station_connection_get_bssid(uint8_t *b) { (void)b; return WIFI_FAILURE; }
wifi_result_t wifi_station_connection_get_channel(int *c) { *c = 0; return WIFI_FAILURE; }
wifi_result_t wifi_set_sta_power(bool on) { (void)on; return WIFI_SUCCESS; }
wifi_result_t wifi_get_user_profiles(wifi_user_profile_list_t **p, int *n) { *p = NULL; *n = 0; return WIFI_FAILURE; }
wifi_result_t wifi_free_user_profiles(wifi_user_profile_list_t **p) { (void)p; return WIFI_SUCCESS; }
wifi_result_t wifi_get_user_profile_ssid(wifi_user_profile_list_t *p, int i, char *s) { (void)p; (void)i; s[0] = 0; return WIFI_FAILURE; }
wifi_result_t wifi_get_user_profile_security(wifi_user_profile_list_t *p, int i, wifi_security_type_t *s) { (void)p; (void)i; (void)s; return WIFI_FAILURE; }

static const megler_wifi_network *of(const megler_wifi_network *n, int count, unsigned long long bssid)
{
    int i;
    for (i = 0; i < count; i++) if (n[i].bssid == bssid) return &n[i];
    return NULL;
}
static void air(const char *json, int mhz) { g_air[g_air_n].json = json; g_air[g_air_n++].mhz = mhz; }

int main(void)
{
    megler_wifi_host h = player_wifi_host();
    megler_wifi_network n[64];
    const megler_wifi_network *w;
    long long t = 0, before;
    int got;
    air("{\"bssid\":\"02:00:00:00:00:01\",\"frequency\":\"2412\",\"signal_level\":\"-55\",\"flags\":[\"WPA2-PSK-CCMP\",\"WPS\",\"ESS\"],\"ssid\":\"One {\\\"x\\\", [1]}\"}", 2412);
    air("{\"bssid\":\"02:00:00:00:00:06\",\"frequency\":2437,\"signal_level\":-71,\"flags\":[\"ESS\"],\"ssid\":\"\\u041a\"}", 2437);
    air("{\"flags\":[\"WPA-PSK-TKIP\",\"ESS\"],\"ssid\":\"flags first\",\"bssid\":\"02:00:00:00:00:0b\",\"frequency\":\"2462\",\"signal_level\":\"-80\"}", 2462);
    air("{\"bssid\":\"02:00:00:00:00:24\",\"frequency\":\"5180\",\"signal_level\":\"-60\",\"flags\":[\"WPA2-EAP-CCMP\",\"ESS\"],\"ssid\":\"five\"}", 5180);
    air("{\"bssid\":\"02:00:00:00:00:03\",\"frequency\":\"2422\",\"signal_level\":\"-66\",\"flags\":[\"WEP\",\"ESS\"],\"ssid\":\"\"}", 2422);
    air("{\"ssid\":\"no address\",\"frequency\":\"2412\"}", 2412);

    printf("a scan of the usual channels, and of others by turns\n");
    g_library_n = 1;
    before = g_clock_ns;
    got = h.scan(NULL, n, 64, &t);
    CHECK(g_scans == 2 && !strncmp(g_asked, "{\"type\":\"active\",\"channels\":[36,40,44,48]}", 42) && g_opened == 0);
    CHECK(g_clock_ns - before < 3000000000LL && t == g_clock_ns);
    CHECK(got == 5);
    w = of(n, got, 0x020000000001ull);
    CHECK(w && w->frequency_mhz == 2412 && w->rssi_dbm == -55 && w->ssid_size == 14 && !memcmp(w->ssid, "One {\"x\", [1]}", 14) && w->security == MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_RSNA_PSK, MEGLER_WIFI_CIPHER_CCMP));
    w = of(n, got, 0x020000000006ull);
    CHECK(w && w->frequency_mhz == 2437 && w->rssi_dbm == -71 && w->security == MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_OPEN, MEGLER_WIFI_CIPHER_NONE));
    w = of(n, got, 0x02000000000bull);
    CHECK(w && w->ssid_size == 11 && w->rssi_dbm == -80 && w->security == MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_WPA_PSK, MEGLER_WIFI_CIPHER_TKIP) && w->phy == MEGLER_WIFI_PHY_ERP);
    w = of(n, got, 0x020000000024ull);
    CHECK(w && w->phy == MEGLER_WIFI_PHY_OFDM && w->security == MEGLER_WIFI_SECURITY(MEGLER_WIFI_AUTH_RSNA, MEGLER_WIFI_CIPHER_CCMP));
    CHECK(of(n, got, 0x0200000000a0ull) != NULL);
    got = h.scan(NULL, n, 64, &t);
    CHECK(g_scans == 4 && strstr(g_asked, "[3,8,9,4]") && got == 6 && of(n, got, 0x020000000003ull) && of(n, got, 0x020000000003ull)->ssid_size == 0);
    printf("what was heard goes after two minutes\n");
    g_air_n = 1;
    g_heard[1] = g_heard[2] = g_heard[3] = g_heard[4] = g_heard[5] = false;
    g_library_n = 0;
    g_clock_ns += 121000000000LL;
    got = h.scan(NULL, n, 64, &t);
    CHECK(got == 1 && n[0].bssid == 0x020000000001ull);
    printf("the service is busy once: what is kept is given, and it is asked again\n");
    g_err = EBUSY;
    got = h.scan(NULL, n, 64, &t);
    CHECK(got == 1 && g_scans == 6);
    g_err = 0;
    got = h.scan(NULL, n, 64, &t);
    CHECK(got == 1 && g_scans == 8);
    printf("the radio off\n");
    g_radio = WIFI_STATUS_RADIO_OFF;
    CHECK(h.scan(NULL, n, 64, &t) == -1 && g_scans == 8);
    g_radio = WIFI_STATUS_RADIO_ON;
    printf("a phone whose service takes no scan, and one that never answers\n");
    h.state(NULL, false);
    g_scans_taken = 1;
    g_kept_n = 0;
    g_err = ENOTSUP;
    g_library_n = 1;
    g_lines = 0;
    CHECK(h.scan(NULL, n, 64, &t) == 1 && g_lines == 1 && g_scans_taken == 0);
    CHECK(h.scan(NULL, n, 64, &t) == 1 && g_lines == 1);
    g_scans_taken = 1;
    g_err = 0;
    g_silent = 1;
    before = g_clock_ns;
    CHECK(h.scan(NULL, n, 64, &t) == 1 && g_scans_taken == 0 && g_clock_ns - before < 5000000000LL && g_opened == 0);
    g_scans_taken = 1;
    g_silent = 0;
    g_no_door = 1;
    CHECK(h.scan(NULL, n, 64, &t) == 1 && g_scans_taken == 0);
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
