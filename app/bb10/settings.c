/*
 * Megler on BlackBerry 10: Megler's settings, as the library app (app/bb10-library) keeps them for every app it made --
 * the file settings.ini in Megler's shared folder (/accounts/1000/shared/misc/megler), "key=value" lines -- and what the
 * player makes of them before the app starts. The keys are the W10M shell's (app/Megler/shell/Settings.h there):
 *
 *   megler.locale          the language and region apps are told ("ru-RU"); none or "phone": the phone's own
 *   megler.night           0 light, 1 dark, none: the phone's (BB10's dark theme is not told an app: light)
 *   megler.accent          the accent colour, RRGGBB in hex; none: Megler's own
 *   megler.timezone        the tzdata zone ("Europe/Moscow"); none: the phone's, as best it is known (local_zone)
 *   megler.location        "phone", or "place" for megler.location.place's "latitude,longitude"
 *   megler.density         the apps' density in dpi (none: by the screen, player.c's density_of)
 *
 * and an app's own, which win over Megler's: app.<package>.locale, app.<package>.night, app.<package>.density.
 */
#include "player.h"

#include <bps/locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define SETTINGS_FILE "/accounts/1000/shared/misc/megler/settings.ini"

static char *g_text;

static const char *find(const char *key, char *out, size_t cap)
{
    const char *p = g_text;
    size_t kl = strlen(key);
    while (p && *p) {
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        if (len > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            size_t vl = len - kl - 1;
            if (vl && p[kl + 1 + vl - 1] == '\r') vl--;
            if (vl >= cap) vl = cap - 1;
            memcpy(out, p + kl + 1, vl);
            out[vl] = 0;
            return out[0] ? out : NULL;
        }
        p = end ? end + 1 : NULL;
    }
    return NULL;
}

/* An app's own setting, else Megler's. */
static const char *setting(const char *package, const char *name, char *out, size_t cap)
{
    char key[300];
    if (package) {
        snprintf(key, sizeof(key), "app.%s.%s", package, name);
        if (find(key, out, cap)) return out;
    }
    snprintf(key, sizeof(key), "megler.%s", name);
    return find(key, out, cap);
}

static void load(void)
{
    FILE *f;
    long n;
    if (g_text) return;
    f = fopen(SETTINGS_FILE, "rb");
    if (!f) { g_text = strdup(""); return; }
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    g_text = (char *)calloc((size_t)(n > 0 ? n : 0) + 1, 1);
    if (n > 0 && fread(g_text, 1, (size_t)n, f) != (size_t)n) g_text[0] = 0;
    fclose(f);
}

/*
 * The phone's zone by name, which BB10 does not give an app: the POSIX zone of the C library ("MSK-3") said as the zone of
 * its offset from UTC, tzdata's Etc/GMT-3 (the sign the other way round, as tzdata has it). Right for a zone without
 * summer time -- Russia's are -- and an hour out during summer time elsewhere; the setting megler.timezone names it.
 */
static bool local_zone(char *out, size_t cap)
{
    /* BB10's own name for it, which its settings publish (the kit read "_CS_TIMEZONE::Asia/Tbilisi" there). */
    {
        FILE *pf = fopen("/pps/services/confstr/_CS_TIMEZONE", "r");
        char line[256];
        while (pf && fgets(line, sizeof(line), pf)) {
            if (!strncmp(line, "_CS_TIMEZONE::", 14) && strchr(line + 14, '/')) {
                char *e = line + strlen(line);
                while (e > line && (e[-1] == '\n' || e[-1] == '\r')) *--e = 0;
                snprintf(out, cap, "%s", line + 14);
                fclose(pf);
                return true;
            }
        }
        if (pf) fclose(pf);
    }
    time_t now = time(NULL);
    struct tm lt, gt;
    long off;
    localtime_r(&now, &lt);
    gmtime_r(&now, &gt);
    off = (long)(lt.tm_hour - gt.tm_hour) * 3600 + (long)(lt.tm_min - gt.tm_min) * 60;
    if (lt.tm_yday != gt.tm_yday) off += (lt.tm_year > gt.tm_year || (lt.tm_year == gt.tm_year && lt.tm_yday > gt.tm_yday)) ? 86400 : -86400;
    if (off % 3600) return false;
    if (off == 0) snprintf(out, cap, "Etc/UTC");
    else snprintf(out, cap, "Etc/GMT%+ld", -off / 3600);
    return true;
}

/* An app's setting, else Megler's (player.h). */
const char *player_setting(const char *package, const char *name, char *out, size_t cap)
{
    load();
    return setting(package, name, out, cap);
}

/* A key of settings.ini set (empty: taken away), the file written again and read again. */
void player_setting_set(const char *key, const char *value)
{
    FILE *f;
    char *p, *line;
    size_t kl = strlen(key);
    free(g_text);
    g_text = NULL;
    load();
    f = fopen(SETTINGS_FILE ".new", "wb");
    if (!f) return;
    for (p = g_text; p && *p; p = line) {
        char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        line = end ? end + 1 : p + len;
        if (len > kl && !strncmp(p, key, kl) && p[kl] == '=') continue;
        if (len) { fwrite(p, 1, len, f); fputc('\n', f); }
    }
    if (value && value[0]) fprintf(f, "%s=%s\n", key, value);
    fclose(f);
    rename(SETTINGS_FILE ".new", SETTINGS_FILE);
    free(g_text);
    g_text = NULL;
    load();
}

/* Megler's language for its own words (strings/<language>.json): the phone's, among those Megler has, else English. */
const char *player_language(void)
{
    static char lang[16];
    char *language = NULL, *country = NULL;
    if (lang[0]) return lang;
    snprintf(lang, sizeof(lang), "en");
    if (locale_get(&language, &country) == BPS_SUCCESS && language) {
        if (!strcmp(language, "ru") || !strcmp(language, "de") || !strcmp(language, "es") || !strcmp(language, "fr") || !strcmp(language, "vi"))
            snprintf(lang, sizeof(lang), "%s", language);
        else if (!strcmp(language, "pt")) snprintf(lang, sizeof(lang), "pt-BR");
        else if (!strcmp(language, "zh")) snprintf(lang, sizeof(lang), "zh-CN");
    }
    bps_free(language);
    bps_free(country);
    return lang;
}

/* Applies the settings for `package` (NULL: Megler's alone); the density the app is to have in *density. */
void player_settings_apply(const char *package, int *density)
{
    char v[256], lang[64] = "";
    uint32_t accent = 0xFF0073CF;   /* BlackBerry's blue: there is no accent of the phone's to give */
    bool night = false;
    load();
    if (setting(package, "locale", v, sizeof(v)) && strcmp(v, "phone")) {
        snprintf(lang, sizeof(lang), "%s", v);
    } else {
        char *language = NULL, *country = NULL;
        if (locale_get(&language, &country) == BPS_SUCCESS && language) {
            if (country && country[0]) snprintf(lang, sizeof(lang), "%s-%s", language, country);
            else snprintf(lang, sizeof(lang), "%s", language);
        }
        bps_free(language);
        bps_free(country);
    }
    if (lang[0]) {
        char *u;
        while ((u = strchr(lang, '_'))) *u = '-';
        megler_set_locale(lang);
    }
    if (setting(package, "night", v, sizeof(v))) night = atoi(v) != 0;
    if (setting(package, "accent", v, sizeof(v))) accent = 0xFF000000u | (uint32_t)strtoul(v, NULL, 16);
    megler_set_theme(accent, night);
    {
        char zone[128] = "(none)";
        if (setting(NULL, "timezone", zone, sizeof(zone)) || local_zone(zone, sizeof(zone))) megler_set_timezone(zone);
        player_log("settings: locale %s, %s, accent %06x, zone %s", lang[0] ? lang : "(none)", night ? "dark" : "light",
                   (unsigned)(accent & 0xFFFFFF), zone);
    }
    if (setting(NULL, "location", v, sizeof(v)) && !strcmp(v, "place")) {
        double la, lo;
        if (setting(NULL, "location.place", v, sizeof(v)) && sscanf(v, "%lf,%lf", &la, &lo) == 2) player_location_place(la, lo);
    }
    if (density && setting(package, "density", v, sizeof(v)) && atoi(v) >= 120 && atoi(v) <= 640) *density = atoi(v);
}

/*
 * Google Play services for an app: Google's own where the library has it (apks/com.google.android.gms.apk, its splits
 * beside it) unless the app or Megler is set to microG (megler.googleServices / app.<package>.googleServices = "microg");
 * mgcagent otherwise (services/mgcagent-gms.apk is the metadata-only GMS manifest APK the framework resolves package and
 * components from; the shared mgcagent daemon serves GmsCore). A legacy services/microg.apk remains a fallback for a
 * library that has no mgcagent metadata. Google Play Store always goes with Google's own when it is there (with microG
 * its front page had no Android ID). The Google Services Framework (services/gsf.apk) goes with either. Paths in `out`
 * (kept for the run), NULL where there is none; *backend is "mgcagent", "apk", or NULL.
 */
#define SHARED_DIR "/accounts/1000/shared/misc/megler"

static bool exists(const char *p)
{
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

void player_services(const char *package, const char **gms, const char **gms_splits, const char **gsf, const char **backend)
{
    static char gms_path[300], splits_path[300], gsf_path[300];
    char v[64];
    bool play_store, want_microg, google, mgcagent;
    const char *what;
    load();
    play_store = package && !strcmp(package, "com.android.vending");
    want_microg = !play_store && setting(package, "googleServices", v, sizeof(v)) && !strcmp(v, "microg");
    google = exists(SHARED_DIR "/apks/com.google.android.gms.apk");
    mgcagent = exists(SHARED_DIR "/services/mgcagent-gms.apk");
    *gms = *gms_splits = *gsf = *backend = NULL;
    if (package && !strcmp(package, "com.google.android.gms")) {
        what = "none: the app is Google Play services itself";
    } else if (google && !want_microg) {
        snprintf(gms_path, sizeof(gms_path), "%s", SHARED_DIR "/apks/com.google.android.gms.apk");
        snprintf(splits_path, sizeof(splits_path), "%s", SHARED_DIR "/apks/com.google.android.gms.apk.splits");
        *gms = gms_path;
        *backend = "apk";
        {
            FILE *probe = fopen(splits_path, "r");
            if (probe) { fclose(probe); *gms_splits = splits_path; }
        }
        what = "Google's own";
    } else if (mgcagent) {
        snprintf(gms_path, sizeof(gms_path), "%s", SHARED_DIR "/services/mgcagent-gms.apk");
        *gms = gms_path;
        *backend = "mgcagent";
        what = want_microg ? "mgcagent's (metadata only)" : "mgcagent's (Google's own is not in the library)";
    } else if (exists(SHARED_DIR "/services/microg.apk")) {
        snprintf(gms_path, sizeof(gms_path), "%s", SHARED_DIR "/services/microg.apk");
        *gms = gms_path;
        *backend = "apk";
        what = want_microg ? "microG's (legacy APK)" : "microG's legacy APK (Google's own is not in the library)";
    } else {
        what = "none: neither Google's own nor microG's is there";
    }
    if (exists(SHARED_DIR "/services/gsf.apk")) {
        snprintf(gsf_path, sizeof(gsf_path), "%s", SHARED_DIR "/services/gsf.apk");
        *gsf = gsf_path;
    }
    player_log("services: Google Play services %s%s", what, *gsf ? ", with the Google Services Framework" : "");
}
