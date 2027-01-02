/*
 * The phone's location for an app (app/bb10/location.c) tried on a PC, with a stand-in for BlackBerry 10's location service
 * that has a clock of its own: what is asked of it and when, what the app is told, and what becomes of each of its errors.
 *
 *     gcc -std=gnu11 -Wall -Itools/pc -Iapp/bb10 -Icore/include -o /tmp/test-location tools/test-location.c -lpthread -ldl && /tmp/test-location
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define LOCATION_PC
static long long g_clock = 5000;
#define EPOCH 1767225600000ll
static long long now_ms(void) { return EPOCH + g_clock; }
static long long clock_ms(void) { return g_clock; }
static int phone_says(void);
#include "../app/bb10/location.c"

static int g_checks, g_failed;
#define CHECK(x) do { g_checks++; if (!(x)) { g_failed++; printf("FAIL %s:%d: %s\n", __func__, __LINE__, #x); } } while (0)

static char g_log[64][300];
static int g_lines;
void player_log(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(g_log[g_lines % 64], sizeof(g_log[0]), fmt, ap);
    va_end(ap);
    printf("    %8.1f  %s\n", g_clock / 1000.0, g_log[g_lines++ % 64]);
}
static int said(const char *what)
{
    int i, n = 0;
    for (i = g_lines > 64 ? g_lines - 64 : 0; i < g_lines; i++) n += strstr(g_log[i % 64], what) != NULL;
    return n;
}
static int g_woken;
void player_wake(void) { g_woken++; }

/* The service. */
struct bps_event_t { int code, error, coarse; double lat, lon, acc; long long utc; int valid, sats; double best; };
static struct { unsigned period; bool last, standby, satellites; int provider; bool on; } S;
static int g_requests, g_stops, g_fail_errno, g_phone = SAYS_NOTHING;
static int phone_says(void) { return g_phone; }
int bps_event_get_domain(bps_event_t *ev) { (void)ev; return 9; }
unsigned bps_event_get_code(bps_event_t *ev) { return (unsigned)ev->code; }
int geolocation_get_domain(void) { return 9; }
void geolocation_set_period(unsigned p) { S.period = p; }
void geolocation_set_accuracy(unsigned a) { (void)a; }
void geolocation_set_response_time(unsigned a) { (void)a; }
void geolocation_set_background(bool b) { S.standby = b; }
void geolocation_set_last_known(bool b) { S.last = b; }
int geolocation_set_provider(geolocation_provider_t p) { S.provider = p; return 0; }
int geolocation_set_fix_type(geolocation_fix_type_t t) { (void)t; return 0; }
void geolocation_set_report_satellite_info(bool b) { S.satellites = b; }
int geolocation_request_events(int f)
{
    (void)f;
    g_requests++;
    if (g_fail_errno) { errno = g_fail_errno; return -1; }
    S.on = true;
    return 0;
}
int geolocation_stop_events(int f) { (void)f; g_stops++; S.on = false; return 0; }
geolocation_provider_t geolocation_event_get_provider(bps_event_t *ev) { return ev->coarse ? GEOLOCATION_PROVIDER_NETWORK : GEOLOCATION_PROVIDER_GNSS; }
bool geolocation_event_is_provider_valid(bps_event_t *ev) { (void)ev; return true; }
double geolocation_event_get_latitude(bps_event_t *ev) { return ev->lat; }
bool geolocation_event_is_latitude_valid(bps_event_t *ev) { return ev->valid; }
double geolocation_event_get_longitude(bps_event_t *ev) { return ev->lon; }
bool geolocation_event_is_longitude_valid(bps_event_t *ev) { return ev->valid; }
double geolocation_event_get_accuracy(bps_event_t *ev) { return ev->acc; }
bool geolocation_event_is_accuracy_valid(bps_event_t *ev) { return ev->acc > 0; }
bool geolocation_event_is_coarse(bps_event_t *ev) { return ev->coarse; }
double geolocation_event_get_altitude(bps_event_t *ev) { (void)ev; return 12; }
bool geolocation_event_is_altitude_valid(bps_event_t *ev) { (void)ev; return true; }
double geolocation_event_get_altitude_accuracy(bps_event_t *ev) { (void)ev; return 3; }
bool geolocation_event_is_altitude_accuracy_valid(bps_event_t *ev) { (void)ev; return true; }
double geolocation_event_get_heading(bps_event_t *ev) { (void)ev; return 90; }
bool geolocation_event_is_heading_valid(bps_event_t *ev) { (void)ev; return true; }
double geolocation_event_get_speed(bps_event_t *ev) { (void)ev; return 2; }
bool geolocation_event_is_speed_valid(bps_event_t *ev) { (void)ev; return true; }
long long geolocation_event_get_utc_time(bps_event_t *ev) { return ev->utc; }
bool geolocation_event_is_utc_time_valid(bps_event_t *ev) { return ev->utc > 0; }
int geolocation_event_get_num_satellites_total(bps_event_t *ev) { return ev->sats; }
bool geolocation_event_is_num_satellites_valid(bps_event_t *ev) { return ev->sats > 0; }
double geolocation_event_get_satellite_carrier_to_noise_ratio(bps_event_t *ev, int i) { return i == 0 ? ev->best : i == 1 ? 0 : ev->best - 5; }
int geolocation_event_get_error_code(bps_event_t *ev) { return ev->error; }

static void turn(int ms)
{
    int i;
    for (i = 0; i < ms; i += 200) {
        g_clock += 200;
        player_location_apply();
    }
}
static void fix(double lat, double lon, double acc, long long utc, int coarse)
{
    bps_event_t ev = { GEOLOCATION_INFO, 0, coarse, lat, lon, acc, utc, 1, 6, 38 };
    CHECK(player_location_event(&ev));
}
static void satellites(int n, double best)
{
    bps_event_t ev = { GEOLOCATION_INFO, 0, 0, 0, 0, 0, 0, 0, n, best };
    CHECK(player_location_event(&ev));
}
static void error(int code)
{
    bps_event_t ev = { GEOLOCATION_ERROR, code, 0, 0, 0, 0, 0, 0, 0, 0 };
    CHECK(player_location_event(&ev));
}
static megler_location_host h;
static void begin(const char *what)
{
    printf("%s\n", what);
    h = player_location_host();
    h.stop(NULL);
    usleep(50000);                                                  /* (a thread that asks how the settings have it ends) */
    g_phone = SAYS_NOTHING;
    g_status = SAYS_NOTHING;
    g_refused = 0;
    g_fail_errno = 0;
    g_has_fix = false;
    g_clock += 100000;
    player_location_apply();
    CHECK(!S.on);
    g_requests = g_stops = g_lines = 0;
}

static void test_last_known(void)
{
    megler_location f;
    begin("the last known place, then a place each second until the first fix");
    CHECK(!h.last(NULL, &f));
    CHECK(h.start(NULL, 60000) && g_woken > 0);
    turn(200);
    CHECK(S.on && S.last && g_requests == 1 && !S.standby && !S.satellites);
    fix(48.2, 16.37, 25, now_ms() - 7200000, 0);
    CHECK(h.last(NULL, &f) && f.latitude == 48.2 && f.time_ms == now_ms() - 7200000);
    CHECK(S.on && !S.last && g_requests == 2 && S.period == 1 && S.provider == GEOLOCATION_PROVIDER_HYBRID && S.standby && S.satellites);
    CHECK(said("last known place: 25 m accurate, 120 min old") == 1);
    satellites(3, 21);
    CHECK(h.last(NULL, &f) && f.latitude == 48.2);                   /* no place of 0, 0 */
    turn(30000);
    CHECK(said("no fix in 30 s: 2 satellites heard, the strongest at 21 dB-Hz") == 1);
    turn(30000);
    CHECK(said("no fix in 60 s, and no satellite is heard") == 1);
    fix(48.21, 16.38, 12, 0, 0);
    CHECK(h.last(NULL, &f) && f.latitude == 48.21 && f.time_ms == now_ms() && f.accuracy_m == 12 && f.source == MEGLER_LOCATION_SATELLITES && f.has == 15);
    CHECK(said("a fix after") == 1 && g_requests == 2);
    /* Found: the period asked for, after half a minute. */
    turn(20000);
    CHECK(g_requests == 2);
    turn(12000);
    CHECK(g_requests == 3 && S.period == 60);
    /* More often: at once. */
    h.start(NULL, 5000);
    turn(200);
    CHECK(g_requests == 4 && S.period == 5);
    /* By turns more seldom and as often: it goes on as it is. */
    h.start(NULL, 60000);
    turn(10000);
    h.start(NULL, 5000);
    turn(25000);
    h.start(NULL, 60000);
    turn(25000);
    CHECK(g_requests == 4 && S.period == 5);
    h.stop(NULL);
    turn(200);
    CHECK(!S.on);
    CHECK(h.last(NULL, &f) && f.latitude == 48.21);
    /* And again: there is a place already, none is asked for that was known. */
    h.start(NULL, 1000);
    turn(200);
    CHECK(S.on && !S.last && S.period == 1);
}

static void test_no_last(void)
{
    megler_location f;
    begin("no last known place; one without a time; no answer");
    h.start(NULL, 1000);
    turn(200);
    error(GEOLOCATION_ERROR_FATAL_NO_LAST_KNOWN_POSITION);
    CHECK(S.on && !S.last && g_requests == 2 && !h.last(NULL, &f));
    begin("(without a time)");
    h.start(NULL, 1000);
    turn(200);
    fix(1, 2, 0, 0, 1);
    CHECK(h.last(NULL, &f) && f.time_ms == now_ms() - 86400000ll && f.accuracy_m == 1000 && f.source == MEGLER_LOCATION_NETWORK);
    begin("(no answer)");
    h.start(NULL, 1000);
    turn(2800);
    CHECK(S.last && g_requests == 1);
    turn(800);
    CHECK(S.on && !S.last && g_requests == 2);
}

static void test_behind(void)
{
    begin("an app out of sight: ten minutes apart, never each second, not while the screen is off");
    h.start(NULL, 600000);
    turn(200);
    error(GEOLOCATION_ERROR_FATAL_NO_LAST_KNOWN_POSITION);
    CHECK(S.period == 600 && !S.standby);
    turn(400000);
    CHECK(g_requests == 2 && said("said nothing") == 0);
    begin("no fix for three minutes: as often as was asked");
    h.start(NULL, 60000);
    turn(200);
    error(GEOLOCATION_ERROR_FATAL_NO_LAST_KNOWN_POSITION);
    turn(179000);
    CHECK(S.period == 1);
    turn(33000);
    CHECK(S.period == 60 && g_requests == 3);
    turn(200000);
    CHECK(g_requests == 3);
    turn(120000);
    CHECK(said("said nothing for 300 s") == 1 && g_requests == 4);
}

static void test_off(void)
{
    begin("the location switched off in the phone's settings: the request's error alone says it");
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_ON);
    h.start(NULL, 1000);
    turn(200);
    error(GEOLOCATION_ERROR_FATAL_DISABLED);
    CHECK(!S.on && h.access(NULL, false) == MEGLER_LOCATION_OFF && said("switched off") == 1);
    turn(4000);
    CHECK(g_requests == 1);
    turn(1200);
    CHECK(g_requests == 2 && !S.last);
    error(GEOLOCATION_ERROR_FATAL_DISABLED);
    h.stop(NULL);
    turn(10200);
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_ON);              /* tried again after ten seconds */
    h.start(NULL, 1000);
    turn(200);
    CHECK(S.on);
    begin("the same, said by the service");
    g_phone = SAYS_OFF;
    g_clock += 3000;
    g_status_at = -1000000;
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_OFF);
    g_phone = SAYS_ON;
    g_clock += 1000;
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_OFF);             /* asked every other second at most */
    g_clock += 1500;
    h.access(NULL, false);
    usleep(100000);
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_ON && said("have it on") == 1);
    h.start(NULL, 1000);
    turn(200);
    error(GEOLOCATION_ERROR_FATAL_DISABLED);
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_ON);
}

static void test_errors(void)
{
    int n;
    begin("not taken with the screen off, then not permitted at all");
    h.start(NULL, 1000);
    turn(200);
    error(GEOLOCATION_ERROR_FATAL_NO_LAST_KNOWN_POSITION);
    CHECK(S.standby);
    error(GEOLOCATION_ERROR_FATAL_PERMISSION);
    CHECK(!S.on && h.access(NULL, false) == MEGLER_LOCATION_ON);
    turn(200);
    CHECK(S.on && !S.standby);
    error(GEOLOCATION_ERROR_FATAL_PERMISSION);
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_DENIED);
    n = g_requests;
    turn(59000);
    CHECK(g_requests == n);
    turn(1200);
    CHECK(g_requests == n + 1);
    begin("the satellites alone where both together are not to be had");
    h.start(NULL, 1000);
    turn(200);
    error(GEOLOCATION_ERROR_FATAL_NO_LAST_KNOWN_POSITION);
    error(GEOLOCATION_ERROR_FATAL_INSUFFICIENT_PROVIDERS);
    turn(200);
    CHECK(S.on && S.provider == GEOLOCATION_PROVIDER_GNSS);
    error(GEOLOCATION_ERROR_FATAL_INSUFFICIENT_PROVIDERS);
    turn(29000);
    CHECK(!S.on);
    turn(1200);
    CHECK(S.on && S.provider == GEOLOCATION_PROVIDER_HYBRID);
    begin("warnings end nothing and are said once; an end does");
    h.start(NULL, 1000);
    turn(200);
    error(GEOLOCATION_ERROR_FATAL_NO_LAST_KNOWN_POSITION);
    n = g_requests;
    error(GEOLOCATION_ERROR_WARN_TIMEOUT);
    error(GEOLOCATION_ERROR_WARN_TIMEOUT);
    error(GEOLOCATION_ERROR_WARN_LOST_TRACKING);
    turn(1000);
    CHECK(S.on && g_requests == n && said("goes on looking") == 2);
    {
        bps_event_t ev = { GEOLOCATION_CANCEL, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
        CHECK(player_location_event(&ev));
        turn(200);
        CHECK(g_requests == n);                                     /* our own stop, told late */
        turn(4000);
        CHECK(player_location_event(&ev));
        turn(5200);
        CHECK(g_requests == n + 1);
    }
    begin("a request that is not taken");
    g_fail_errno = EACCES;
    h.start(NULL, 1000);
    turn(200);
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_DENIED && g_requests == 1);
    g_fail_errno = 0;
    turn(60200);
    CHECK(S.on && !S.last && g_requests == 2);
    fix(3, 4, 5, 0, 0);
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_ON);
}

static void test_place(void)
{
    megler_location f;
    begin("a place set by hand");
    player_location_place(10, 20);
    h.start(NULL, 1000);
    turn(1000);
    CHECK(g_requests == 0 && h.last(NULL, &f) && f.latitude == 10 && f.longitude == 20 && f.time_ms > now_ms() - 1000);
    g_phone = SAYS_OFF;
    CHECK(h.access(NULL, false) == MEGLER_LOCATION_ON);
    usleep(50000);
}

int main(void)
{
    test_last_known();
    test_no_last();
    test_behind();
    test_off();
    test_errors();
    test_place();
    printf("%d checks, %d failed\n", g_checks, g_failed);
    return g_failed != 0;
}
