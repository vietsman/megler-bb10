/*
 * The phone's location for an app (megler_location_host), with BlackBerry 10's BPS (bps/geolocation.h).
 *
 * BPS delivers its events to the thread that asked for them, the player's main loop (player.c): the app's threads say what
 * is wanted (start, stop), the loop asks BPS for it at its next turn (player_location_apply, a fifth of a second at most)
 * and hands each event over here (player_location_event).
 *
 * What finds the phone here is the satellites, and Google's network location in the apps that have Google Play services, by
 * the Wi-Fi networks around the phone (wifi.c): BlackBerry's own servers for a place by Wi-Fi and cells answer no more, and
 * with them the satellites' first fix has no help either and may take minutes. So
 *   - the place the phone found last, whichever app asked for it, is asked first: it comes at once, with its time;
 *   - until the first fix a place is asked every second however seldom the app wants one (the location service lets the
 *     receiver rest between two far apart), three minutes at most;
 *   - a request asked more often than before is asked anew, as BPS takes a period only with a request; asked more seldom, it
 *     goes on as it is for half a minute, as an app asks both by turns;
 *   - an error that ends a request (GEOLOCATION_ERROR_FATAL_*) has it asked again: at once without what the service did not
 *     take, or later; and the app is told that the location is off where the phone's settings have it so;
 *   - the log says how many satellites are heard while there is no fix.
 */
#include "player.h"

#include <bps/bps.h>
#include <bps/geolocation.h>
#include <dlfcn.h>
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_want_ms = -1;             /* -1: not wanted */
static megler_location g_fix;
static bool g_has_fix, g_place_set;

#ifndef LOCATION_PC
static long long now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

static long long clock_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}
#endif

/* -------------------------------------------------------------------------------- is the phone's location switched on */

/*
 * The location service says itself whether it is on (location_manager_get_status, liblocation_manager.so): a call that waits
 * for its answer, so it is made by a thread of its own, every other second at most and only while somebody asks. Where the
 * library is missing, or gives no answer, what the requests' own errors said counts.
 */
enum { SAYS_NOTHING, SAYS_ON, SAYS_OFF };
static volatile int g_status = SAYS_NOTHING;
static volatile bool g_asking_status;
static volatile long long g_status_at = -1000000;
static volatile long long g_refused_at = -1000000;      /* a request ended because the location is off (clock_ms) */
static volatile int g_refused;                          /* MEGLER_LOCATION_OFF or _DENIED by it; 0: no */

#ifndef LOCATION_PC
static int phone_says(void)
{
    static int (*ask)(bool *);
    static bool looked;
    bool on = true;
    if (!looked) {
        void *lib = dlopen("liblocation_manager.so.1", RTLD_NOW);
        if (!lib) lib = dlopen("liblocation_manager.so", RTLD_NOW);
        if (lib) ask = (int (*)(bool *))dlsym(lib, "location_manager_get_status");
        looked = true;
    }
    return !ask || ask(&on) != 0 ? SAYS_NOTHING : on ? SAYS_ON : SAYS_OFF;
}
#endif

static void *status_main(void *unused)
{
    int says = phone_says();
    (void)unused;
    if (says != g_status) player_log("location: the phone's settings have it %s", says == SAYS_ON ? "on" : says == SAYS_OFF ? "off" : "nobody says how");
    g_status = says;
    g_status_at = clock_ms();
    __sync_lock_release(&g_asking_status);
    return NULL;
}

static void look_at_status(void)
{
    pthread_t t;
    int i;
    const bool first = g_status_at < 0;
    if (clock_ms() - g_status_at < 2000 || __sync_lock_test_and_set(&g_asking_status, 1)) return;
    if (pthread_create(&t, NULL, status_main, NULL) != 0) {
        __sync_lock_release(&g_asking_status);
        return;
    }
    pthread_detach(t);
    for (i = 0; first && g_asking_status && i < 10; i++) usleep(10000);
}

static int MEGLER_CB l_access(void *user, bool ask)
{
    const int refused = g_refused;
    (void)user;
    (void)ask;
    if (g_place_set) return MEGLER_LOCATION_ON;
    look_at_status();
    if (g_status == SAYS_OFF) return MEGLER_LOCATION_OFF;
    /* (What an error said holds for ten seconds, or until the service itself says that the location is on: then it is tried again.) */
    if (refused == MEGLER_LOCATION_OFF && g_status == SAYS_ON) return MEGLER_LOCATION_ON;
    if (refused && clock_ms() - g_refused_at < (refused == MEGLER_LOCATION_OFF ? 10000 : 60000)) return refused;
    return MEGLER_LOCATION_ON;
}

/* ---------------------------------------------------------------------------------------------- what the app asks for */

/* Megler's setting "a place set by hand" (settings.c): every fix is that place, and the phone's own is never asked. */
void player_location_place(double latitude, double longitude)
{
    pthread_mutex_lock(&g_lock);
    memset(&g_fix, 0, sizeof(g_fix));
    g_fix.latitude = latitude;
    g_fix.longitude = longitude;
    g_fix.accuracy_m = 20;
    g_fix.time_ms = 0;
    g_fix.source = MEGLER_LOCATION_NETWORK;
    g_has_fix = true;
    g_place_set = true;
    pthread_mutex_unlock(&g_lock);
    player_log("location: a place set in Megler's settings");
}

static bool MEGLER_CB l_start(void *user, int interval_ms)
{
    (void)user;
    g_want_ms = interval_ms < 1000 ? 1000 : interval_ms;
    player_wake();
    return true;
}

static void MEGLER_CB l_stop(void *user)
{
    (void)user;
    g_want_ms = -1;
    player_wake();
}

static bool MEGLER_CB l_last(void *user, megler_location *fix)
{
    bool has;
    (void)user;
    pthread_mutex_lock(&g_lock);
    has = g_has_fix;
    if (has) *fix = g_fix;
    pthread_mutex_unlock(&g_lock);
    if (has && g_place_set) {
        /* (A new fix as often as one is asked for, once a minute for whoever only looks: with the time of the asking each call had one, and what is told of every fix was told four times a second.) */
        const long long every = g_want_ms > 0 ? g_want_ms : 60000, now = now_ms();
        fix->time_ms = now - now % every;
    }
    return has;
}

megler_location_host player_location_host(void)
{
    megler_location_host h;
    memset(&h, 0, sizeof(h));
    h.access = l_access;
    h.start = l_start;
    h.stop = l_stop;
    h.last = l_last;
    return h;
}

/* ------------------------------------------------------------------------------------- the main loop's part of it */

#define LAST_WAIT_MS 3000               /* for the last known place: it comes at once, or not at all */
#define FIRST_FIX_MS 180000             /* a place each second for so long, until the first fix */
#define SLOWER_AFTER_MS 30000
#define NOTHING_MS 300000               /* no event of a request for so long: it is asked anew */
#define BEHIND_S 600                    /* what an app out of sight is given (megler.LocationService) */

enum { NOT_ASKED, ASKED_LAST, FOLLOWED, WAITS };

static struct {
    int state;
    int period_s;                       /* the request's */
    geolocation_provider_t provider;
    bool standby;                       /* asked to go on with the screen off */
    bool found;                         /* a fix since it is followed */
    long long since, at, heard, again, slower;     /* clock_ms: followed since, the request's, its last event's, to be asked again at; a longer period wanted since (0: not) */
    long long said;                     /* the last line about no fix */
    int lines;
    int satellites, strongest;          /* heard since that line, the most and the best (dB-Hz) */
    unsigned warned;
} L;

static const char *error_name(int code)
{
    switch (code) {
    case GEOLOCATION_ERROR_FATAL_DISABLED: return "the location is switched off in the phone's settings";
    case GEOLOCATION_ERROR_FATAL_NO_LAST_KNOWN_POSITION: return "no last known place";
    case GEOLOCATION_ERROR_FATAL_INSUFFICIENT_PROVIDERS: return "nothing that finds the phone is to be had";
    case GEOLOCATION_ERROR_FATAL_INVALID_REQUEST: return "a request it does not take";
    case GEOLOCATION_ERROR_FATAL_PERMISSION: return "no permission for it (access_location_services)";
    case GEOLOCATION_ERROR_WARN_TIMEOUT: return "no fix in its time, it goes on looking";
    case GEOLOCATION_ERROR_WARN_LOST_TRACKING: return "the fix was lost, it goes on looking";
    case GEOLOCATION_ERROR_WARN_STATIONARY: return "the phone does not move: no more fixes until it does";
    default: return "an error without a name";
    }
}

static void refused_is(int access)
{
    g_refused = access;
    g_refused_at = clock_ms();
}

static void wait_ms(int ms)
{
    L.state = WAITS;
    L.again = clock_ms() + ms;
}

static int period_wanted(void)
{
    const int s = g_want_ms / 1000 > 0 ? g_want_ms / 1000 : 1;
    return !L.found && s < BEHIND_S && clock_ms() - L.since < FIRST_FIX_MS ? 1 : s;
}

static void ask(bool last)
{
    const long long t = clock_ms();
    const int period = period_wanted();
    if (L.state == ASKED_LAST || L.state == FOLLOWED) geolocation_stop_events(0);
    geolocation_set_last_known(last);
    geolocation_set_provider(L.provider);
    geolocation_set_fix_type(GEOLOCATION_FIX_TYPE_BEST);
    geolocation_set_period((unsigned)period);
    geolocation_set_accuracy(0);
    geolocation_set_response_time(0);
    geolocation_set_background(L.standby && !last);
    geolocation_set_report_satellite_info(!last);
    L.at = L.heard = t;
    L.slower = 0;
    errno = 0;
    if (geolocation_request_events(0) != BPS_SUCCESS) {
        player_log("location: not taken (%s; the access_location_services permission?)", strerror(errno));
        if (errno == EPERM || errno == EACCES) refused_is(MEGLER_LOCATION_DENIED);
        wait_ms(60000);
        return;
    }
    L.state = last ? ASKED_LAST : FOLLOWED;
    if (last) return;
    if (period != L.period_s) player_log("location: a fix every %d s", period);
    L.period_s = period;
}

void player_location_apply(void)
{
    const int want = g_place_set ? -1 : g_want_ms;
    const long long t = clock_ms();
    if (want < 0) {
        if (L.state == ASKED_LAST || L.state == FOLLOWED) geolocation_stop_events(0);
        L.state = NOT_ASKED;
        return;
    }
    switch (L.state) {
    case NOT_ASKED:
        memset(&L, 0, sizeof(L));
        L.since = L.said = t;
        L.provider = GEOLOCATION_PROVIDER_HYBRID;
        L.standby = want / 1000 < BEHIND_S;
        ask(!g_has_fix);
        return;
    case ASKED_LAST:
        if (t - L.at >= LAST_WAIT_MS) ask(false);
        return;
    case WAITS:
        if (t >= L.again) ask(false);
        return;
    default:
        break;
    }
    if (period_wanted() < L.period_s) ask(false);
    else if (period_wanted() == L.period_s) L.slower = 0;
    else if (!L.slower) L.slower = t;
    else if (t - L.slower >= SLOWER_AFTER_MS) ask(false);
    if (t - L.heard >= NOTHING_MS && t - L.heard >= 3000ll * L.period_s) {
        player_log("location: the location service said nothing for %d s: it is asked anew", (int)((t - L.heard) / 1000));
        ask(false);
    }
    if (!L.found && t - L.said >= 30000 && L.lines < 10) {
        L.lines++;
        L.said = t;
        if (L.satellites) player_log("location: no fix in %d s: %d satellite%s heard, the strongest at %d dB-Hz (four at 30 and more are wanted for one)", (int)((t - L.since) / 1000), L.satellites, L.satellites == 1 ? "" : "s", L.strongest);
        else player_log("location: no fix in %d s, and no satellite is heard", (int)((t - L.since) / 1000));
        L.satellites = L.strongest = 0;
    }
}

static void place_of(bps_event_t *ev, bool last)
{
    megler_location f;
    long long now = now_ms(), utc = geolocation_event_is_utc_time_valid(ev) ? geolocation_event_get_utc_time(ev) : 0;
    bool network = geolocation_event_is_coarse(ev);
    if (geolocation_event_is_provider_valid(ev)) network = network || geolocation_event_get_provider(ev) == GEOLOCATION_PROVIDER_NETWORK;
    memset(&f, 0, sizeof(f));
    f.latitude = geolocation_event_get_latitude(ev);
    f.longitude = geolocation_event_get_longitude(ev);
    /* (Android's fixes all say how accurate they are, and apps leave one that does not alone.) */
    f.accuracy_m = geolocation_event_is_accuracy_valid(ev) ? (float)geolocation_event_get_accuracy(ev) : network ? 1000 : 50;
    if (geolocation_event_is_altitude_valid(ev)) {
        f.altitude = geolocation_event_get_altitude(ev);
        f.has |= MEGLER_LOCATION_HAS_ALTITUDE;
    }
    if (geolocation_event_is_altitude_accuracy_valid(ev)) {
        f.altitude_accuracy_m = (float)geolocation_event_get_altitude_accuracy(ev);
        f.has |= MEGLER_LOCATION_HAS_ALTITUDE_ACCURACY;
    }
    if (geolocation_event_is_speed_valid(ev)) {
        f.speed_mps = (float)geolocation_event_get_speed(ev);
        f.has |= MEGLER_LOCATION_HAS_SPEED;
    }
    if (geolocation_event_is_heading_valid(ev)) {
        f.bearing_deg = (float)geolocation_event_get_heading(ev);
        f.has |= MEGLER_LOCATION_HAS_BEARING;
    }
    f.source = network ? MEGLER_LOCATION_NETWORK : MEGLER_LOCATION_SATELLITES;
    f.time_ms = now;
    /* (A last known place that does not say when it was found is told as a day old: a map opens there, and nobody takes it for where the phone is.) */
    if (last) f.time_ms = utc > 0 && utc <= now ? utc : now - 86400000ll;
    pthread_mutex_lock(&g_lock);
    if (!last || !g_has_fix) g_fix = f;
    g_has_fix = true;
    pthread_mutex_unlock(&g_lock);
    if (last) player_log("location: the phone's last known place: %d m accurate, %d min old", (int)(f.accuracy_m + 0.5f), (int)((now - f.time_ms) / 60000));
    else if (!L.found) player_log("location: a fix after %d s, %d m accurate, by %s", (int)((clock_ms() - L.since) / 1000), (int)(f.accuracy_m + 0.5f), network ? "the network" : "the satellites");
    if (!last) L.found = true;
}

static void failed(int code)
{
    if (code >= GEOLOCATION_ERROR_WARN_TIMEOUT) {
        const unsigned bit = 1u << (code & 15);
        if (!(L.warned & bit)) player_log("location: %s", error_name(code));
        L.warned |= bit;
        return;
    }
    if (L.state == ASKED_LAST && code != GEOLOCATION_ERROR_FATAL_DISABLED && code != GEOLOCATION_ERROR_FATAL_PERMISSION) {
        ask(false);
        return;
    }
    if (L.state != ASKED_LAST && L.state != FOLLOWED) return;
    player_log("location: the location service ended the request: %s (%d)", error_name(code), code);
    geolocation_stop_events(0);
    L.state = WAITS;
    L.again = clock_ms();
    switch (code) {
    case GEOLOCATION_ERROR_FATAL_DISABLED:
        refused_is(MEGLER_LOCATION_OFF);
        wait_ms(5000);
        break;
    case GEOLOCATION_ERROR_FATAL_PERMISSION:
        if (L.standby) L.standby = false;               /* (asked at once without going on while the screen is off) */
        else {
            refused_is(MEGLER_LOCATION_DENIED);
            wait_ms(60000);
        }
        break;
    case GEOLOCATION_ERROR_FATAL_INSUFFICIENT_PROVIDERS:
        /* (The satellites alone, where the two together are not to be had; both again a while after.) */
        if (L.provider == GEOLOCATION_PROVIDER_HYBRID) L.provider = GEOLOCATION_PROVIDER_GNSS;
        else {
            L.provider = GEOLOCATION_PROVIDER_HYBRID;
            wait_ms(30000);
        }
        break;
    default:
        if (L.standby) L.standby = false;
        else wait_ms(30000);
        break;
    }
}

/* A BPS event of the location's: true when it was one. */
bool player_location_event(bps_event_t *ev)
{
    if (bps_event_get_domain(ev) != geolocation_get_domain()) return false;
    if (L.state == NOT_ASKED || L.state == WAITS) return true;          /* (of a request that is over) */
    L.heard = clock_ms();
    switch (bps_event_get_code(ev)) {
    case GEOLOCATION_INFO: {
        const bool last = L.state == ASKED_LAST;
        g_refused = 0;
        if (!last && !L.found && geolocation_event_is_num_satellites_valid(ev)) {
            int i, n = geolocation_event_get_num_satellites_total(ev), heard = 0;
            for (i = 0; i < n; i++) {
                const int dbhz = (int)geolocation_event_get_satellite_carrier_to_noise_ratio(ev, i);
                if (dbhz > 0) heard++;
                if (dbhz > L.strongest) L.strongest = dbhz;
            }
            if (heard > L.satellites) L.satellites = heard;
        }
        /* (An event may tell of the satellites alone, and one of no place is not a fix at 0, 0.) */
        if (geolocation_event_is_latitude_valid(ev) && geolocation_event_is_longitude_valid(ev)) place_of(ev, last);
        if (last) ask(false);
        break;
    }
    case GEOLOCATION_ERROR:
        failed(geolocation_event_get_error_code(ev));
        break;
    case GEOLOCATION_CANCEL:
        /* (Our own stops may be told so too, just after a new request.) */
        if (clock_ms() - L.at > 3000) {
            player_log("location: the location service ended the request");
            wait_ms(5000);
        }
        break;
    default:
        break;
    }
    return true;
}
