/*
 * The phone's sensors for an app (megler_sensor_host), with BlackBerry 10's BPS. (The location is location.c's, the
 * microphone mic.c's.)
 *
 * BPS delivers a sensor's events to the thread that asked for them, which is the player's main loop
 * (player.c): the app's threads ask (start, stop) by changing what is wanted, and the loop asks BPS for it at its next turn
 * (player_devices_apply, a fifth of a second at most), and hands each event over here (player_devices_event).
 *
 * The core takes sensors as Windows reads them (megler.h): BB10's are Android's own way (m/s^2 with the gravity +9.81 on
 * z lying face up, rad/s, microtesla, lux, cm), so the accelerometers are turned into g the other way about and the
 * gyroscope into degrees a second.
 */
#include "player.h"

#include <bps/audiodevice.h>
#include <bps/bps.h>
#include <bps/sensor.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------------------------------------------------------------- sensors */

static const struct { int kind; sensor_type_t type; const char *name; double range; } k_sensors[] = {
    { MEGLER_SENSOR_ACCELEROMETER, SENSOR_TYPE_ACCELEROMETER, "BlackBerry accelerometer", 2 },
    { MEGLER_SENSOR_GRAVITY, SENSOR_TYPE_GRAVITY, "BlackBerry gravity", 1 },
    { MEGLER_SENSOR_LINEAR_ACCELERATION, SENSOR_TYPE_LINEAR_ACCEL, "BlackBerry linear acceleration", 2 },
    { MEGLER_SENSOR_GYROMETER, SENSOR_TYPE_GYROSCOPE, "BlackBerry gyroscope", 2000 },
    { MEGLER_SENSOR_MAGNETOMETER, SENSOR_TYPE_MAGNETOMETER, "BlackBerry magnetometer", 1200 },
    { MEGLER_SENSOR_LIGHT, SENSOR_TYPE_LIGHT, "BlackBerry light", 10000 },
    { MEGLER_SENSOR_PROXIMITY, SENSOR_TYPE_PROXIMITY, "BlackBerry proximity", 50 },
};
#define NSENSORS ((int)(sizeof(k_sensors) / sizeof(k_sensors[0])))

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_want_ms[NSENSORS];                  /* -1 not wanted, else the interval */
static int g_have_ms[NSENSORS];                  /* what BPS was last asked for */
static bool g_supported[NSENSORS], g_listed;

static int MEGLER_CB s_list(void *user, megler_sensor_info *info, int max)
{
    int i, n = 0;
    (void)user;
    for (i = 0; i < NSENSORS && n < max; i++) {
        if (!g_listed) g_supported[i] = sensor_is_supported(k_sensors[i].type);
        if (!g_supported[i]) continue;
        memset(&info[n], 0, sizeof(info[n]));
        info[n].kind = k_sensors[i].kind;
        snprintf(info[n].name, sizeof(info[n].name), "%s", k_sensors[i].name);
        snprintf(info[n].vendor, sizeof(info[n].vendor), "BlackBerry");
        info[n].min_interval_ms = k_sensors[i].kind == MEGLER_SENSOR_LIGHT || k_sensors[i].kind == MEGLER_SENSOR_PROXIMITY ? 0 : 5;
        info[n].max_range = k_sensors[i].range;
        n++;
    }
    g_listed = true;
    return n;
}

static int index_of(int kind)
{
    int i;
    for (i = 0; i < NSENSORS; i++)
        if (k_sensors[i].kind == kind) return i;
    return -1;
}

static void MEGLER_CB s_start(void *user, int kind, int interval_ms)
{
    int i = index_of(kind);
    (void)user;
    if (i < 0) return;
    pthread_mutex_lock(&g_lock);
    g_want_ms[i] = interval_ms < 5 ? 5 : interval_ms;
    pthread_mutex_unlock(&g_lock);
}

static void MEGLER_CB s_stop(void *user, int kind)
{
    int i = index_of(kind);
    (void)user;
    if (i < 0) return;
    pthread_mutex_lock(&g_lock);
    g_want_ms[i] = -1;
    pthread_mutex_unlock(&g_lock);
}

megler_sensor_host player_sensor_host(void)
{
    megler_sensor_host h;
    int i;
    for (i = 0; i < NSENSORS; i++) g_want_ms[i] = g_have_ms[i] = -1;
    memset(&h, 0, sizeof(h));
    h.list = s_list;
    h.start = s_start;
    h.stop = s_stop;
    return h;
}

/* ------------------------------------------------------------------------------------- the main loop's part of it */

/* What is wanted, asked of BPS: on the main loop's thread, the one its events come to. */
/*
 * Where the phone's sound goes (bps/audiodevice.h: an event at the start and at each change), told to the app in Android's
 * words (megler_set_audio_output): headphones in the jack, Bluetooth, HDMI -- an app hears ACTION_HEADSET_PLUG, and
 * ACTION_AUDIO_BECOMING_NOISY as the headphones go (a music app pauses on it).
 */
static bool g_route_asked;

static void route_told(audiodevice_device_t d, const char *path)
{
    static int said = -1;
    int type;
    const char *name;
    switch (d) {
    case AUDIODEVICE_DEVICE_HEADPHONE: type = MEGLER_AUDIO_OUT_WIRED_HEADPHONES, name = "Headphones"; break;
    case AUDIODEVICE_DEVICE_HEADSET: type = MEGLER_AUDIO_OUT_WIRED_HEADSET, name = "Headset"; break;
    case AUDIODEVICE_DEVICE_A2DP: type = MEGLER_AUDIO_OUT_BLUETOOTH_A2DP, name = "Bluetooth"; break;
    case AUDIODEVICE_DEVICE_BTSCO: type = MEGLER_AUDIO_OUT_BLUETOOTH_SCO, name = "Bluetooth headset"; break;
    case AUDIODEVICE_DEVICE_HDMI: type = MEGLER_AUDIO_OUT_HDMI, name = "HDMI"; break;
    case AUDIODEVICE_DEVICE_LINEOUT:
    case AUDIODEVICE_DEVICE_TOSLINK: type = MEGLER_AUDIO_OUT_LINE, name = "Line out"; break;
    default: type = MEGLER_AUDIO_OUT_SPEAKER, name = NULL; break;
    }
    if (type != said) player_log("audio: the phone's sound goes to device %d (%s): Android's output type %d", (int)d, path ? path : "?", type);
    said = type;
    player_audio_path(path);
    megler_set_audio_output(type, name);
}

void player_devices_apply(void)
{
    int i, want;
    if (!g_route_asked) {
        g_route_asked = true;
        if (audiodevice_request_events(0) != BPS_SUCCESS) player_log("audio: the output device's changes are not told");
    }
    for (i = 0; i < NSENSORS; i++) {
        pthread_mutex_lock(&g_lock);
        want = g_want_ms[i];
        pthread_mutex_unlock(&g_lock);
        if (want == g_have_ms[i]) continue;
        if (want < 0) {
            sensor_stop_events(k_sensors[i].type);
        } else {
            sensor_set_rate(k_sensors[i].type, (unsigned)want * 1000u);
            sensor_set_skip_duplicates(k_sensors[i].type, k_sensors[i].kind == MEGLER_SENSOR_LIGHT || k_sensors[i].kind == MEGLER_SENSOR_PROXIMITY);
            if (g_have_ms[i] < 0 && sensor_request_events(k_sensors[i].type) != BPS_SUCCESS) player_log("sensors: %s refused", k_sensors[i].name);
            else player_log("sensors: %s every %d ms", k_sensors[i].name, want);
        }
        g_have_ms[i] = want;
    }
    player_location_apply();
}

/* A BPS event of the sensors' or the location's domain: true when it was one. */
bool player_devices_event(bps_event_t *ev)
{
    int domain = bps_event_get_domain(ev);
    if (g_route_asked && domain == audiodevice_get_domain()) {
        if (bps_event_get_code(ev) == AUDIODEVICE_INFO) route_told(audiodevice_event_get_device(ev), audiodevice_event_get_path(ev));
        return true;
    }
    if (domain == sensor_get_domain()) {
        int code = (int)bps_event_get_code(ev), i;
        megler_sensor_sample s;
        float x = 0, y = 0, z = 0;
        memset(&s, 0, sizeof(s));
        for (i = 0; i < NSENSORS; i++) {
            static const int readings[] = { SENSOR_ACCELEROMETER_READING, SENSOR_GRAVITY_READING, SENSOR_LINEAR_ACCEL_READING, SENSOR_GYROSCOPE_READING,
                                            SENSOR_MAGNETOMETER_READING, SENSOR_LIGHT_READING, SENSOR_PROXIMITY_READING };
            if (readings[i] == code) break;
        }
        if (i == NSENSORS) return true;
        s.kind = k_sensors[i].kind;
        s.accuracy = MEGLER_SENSOR_ACCURACY_UNKNOWN;
        switch (s.kind) {
        case MEGLER_SENSOR_LIGHT:
            s.values[0] = sensor_event_get_illuminance(ev);
            break;
        case MEGLER_SENSOR_PROXIMITY: {
            float cm = sensor_event_get_proximity(ev), norm = sensor_event_get_proximity_normalized(ev);
            s.values[0] = norm < 0.5f ? 1 : 0;
            s.values[1] = cm >= 0 ? cm * 10 : -1;
            break;
        }
        default:
            sensor_event_get_xyz(ev, &x, &y, &z);
            if (s.kind == MEGLER_SENSOR_GYROMETER) {
                s.values[0] = x * 180.0 / M_PI;
                s.values[1] = y * 180.0 / M_PI;
                s.values[2] = z * 180.0 / M_PI;
            } else if (s.kind == MEGLER_SENSOR_MAGNETOMETER) {
                s.values[0] = x;
                s.values[1] = y;
                s.values[2] = z;
            } else {
                /* m/s^2, Android's way, to g as Windows has them (the core turns them back). */
                s.values[0] = -x / 9.80665;
                s.values[1] = -y / 9.80665;
                s.values[2] = -z / 9.80665;
            }
            break;
        }
        megler_sensor_push(&s);
        return true;
    }
    return player_location_event(ev);
}
