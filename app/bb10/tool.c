/*
 * Megler on BlackBerry 10: the player's tools -- what Megler's library app (app/bb10-library) and the test kit
 * (tools/kit-bb10) ask of the core and of the phone, run as `megler-player --tool <name> ...`, each writing its answer to
 * stdout and returning 0 when it worked:
 *
 *   version                               the core's version
 *   open <package>                        a Megler app opened in front (its invoke target)
 *   fetch <url> <out> [ca-dir | sha256:<what it has to be>]
 *                                         an HTTPS GET into a file (fetch.c)
 *   update <url> <out> sha256:<what it has to be> <its size> <the installed package's folder> [ca-dir]
 *                                         a newer Megler's package, of which only what changed is downloaded (update.c)
 *   untar <tar> <folder> [<folder of the root before>]
 *                                         the Android root unpacked, but for what is there already (untar.c)
 *   root-update <tar> <large files' folder> <their list> <root>
 *                                         the root in use made that one, where it is whole: only what is other in it
 *   report <apk> [splits]                 the APK's report (megler_apk_report): package, label, version, kind, ...
 *   icon <apk> <out.png> [splits]         its launcher icon as a PNG (megler_apk_icon)
 *   unpack <bundle> <apk> <splits> <dpi> <languages>
 *                                         an .apks/.xapk/.apkm made X.apk and X.apk.splits (megler_bundle_unpack)
 *   bar <out.bar> <id> <label> <version> <icon.png> <player> <arg>...
 *                                         an app of its own for the home screen: a development-mode BAR, unsigned, made
 *                                         here as BlackBerry's packager makes one (docs/PORT-STATUS.md, "Apps on the home
 *                                         screen"), whose program is the player with these arguments
 *   root <script>                         runs a shell script as root (see root_run) and prints what it printed
 *   same <file> <file>                    whether they have the same bytes: 0; 1 they have not, 2 they are one file by two names
 *   pack <new ZIP> <folder> <name>...     these files and folders of that folder in one ZIP: all of Megler's logs, for a report
 *   root-check                            whether root is to be had, and how
 *   install <bar>                         installs a BAR through the Application Installer, as root
 *   uninstall <id>                        takes away the installed apps whose id starts <id>. (megler.<package>.)
 *   launch <id>                           starts an installed app by its id (as the launcher does)
 *   clear-data <storage> <package>        asks the app's data cleared at its next start (megler_ask_clear_data)
 *   clear-cache <storage> <package>       asks its cache cleared at its next start
 *   shot <out.bmp>                        the whole screen as it is (root: the display manager's context)
 *   tap <x> <y> | swipe <x1> <y1> <x2> <y2> <ms> | mouse, pad, key: what is not a finger (tool_input)
 *   media play|pause|next|previous|stop: the Now Playing controls' button, as the lock screen's sends it; media status:
 *   what the controls are told (state, track, artist, album, artwork)
 *                                         a finger on the screen, in the display's pixels (root: an input provider)
 */
#include "fetch.h"
#include "untar.h"
#include "zipout.h"
#include "update.h"
#include "player.h"
#include "root.h"

#include <bps/bps.h>
#include <bps/mediacontroller.h>
#include <bps/screencapture.h>
#include <sys/keycodes.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "zlib.h"

bool mg_gfx_write_bmp(const char *host_path, const void *pixels, int width, int height, int stride);
extern char **environ;

/* ------------------------------------------------------------------------------------------------------------ files */

static uint8_t *read_all(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    uint8_t *data;
    long n;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    n = ftell(f);
    fseek(f, 0, SEEK_SET);
    data = (uint8_t *)malloc(n > 0 ? (size_t)n : 1);
    if (!data || (n > 0 && fread(data, 1, (size_t)n, f) != (size_t)n)) {
        free(data);
        fclose(f);
        return NULL;
    }
    fclose(f);
    *size = (size_t)n;
    return data;
}

/* ---------------------------------------------------------------------------------------------------------- SHA-512 */

typedef struct sha512 {
    uint64_t h[8];
    uint8_t buf[128];
    uint64_t total;
    size_t used;
} sha512;

static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL, 0x3956c25bf348b538ULL,
    0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL, 0xd807aa98a3030242ULL, 0x12835b0145706fbeULL,
    0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL, 0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL,
    0xc19bf174cf692694ULL, 0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
    0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL, 0x983e5152ee66dfabULL,
    0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL, 0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL,
    0x06ca6351e003826fULL, 0x142929670a0e6e70ULL, 0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL,
    0x53380d139d95b3dfULL, 0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL, 0xd192e819d6ef5218ULL,
    0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL, 0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL,
    0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL, 0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL,
    0x682e6ff3d6b2b8a3ULL, 0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
    0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL, 0xca273eceea26619cULL,
    0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL, 0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL,
    0x113f9804bef90daeULL, 0x1b710b35131c471bULL, 0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL,
    0x431d67c49c100d4cULL, 0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL,
};

#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static void sha512_block(sha512 *s, const uint8_t *p)
{
    uint64_t w[80], a, b, c, d, e, f, g, h, t1, t2;
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = 0;
        for (int k = 0; k < 8; k++) w[i] = (w[i] << 8) | p[i * 8 + k];
    }
    for (i = 16; i < 80; i++) {
        uint64_t s0 = ROR64(w[i - 15], 1) ^ ROR64(w[i - 15], 8) ^ (w[i - 15] >> 7);
        uint64_t s1 = ROR64(w[i - 2], 19) ^ ROR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3]; e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 80; i++) {
        t1 = h + (ROR64(e, 14) ^ ROR64(e, 18) ^ ROR64(e, 41)) + ((e & f) ^ (~e & g)) + K512[i] + w[i];
        t2 = (ROR64(a, 28) ^ ROR64(a, 34) ^ ROR64(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static void sha512_init(sha512 *s)
{
    static const uint64_t iv[8] = { 0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
                                    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL };
    memcpy(s->h, iv, sizeof(iv));
    s->total = 0;
    s->used = 0;
}

static void sha512_add(sha512 *s, const uint8_t *p, size_t n)
{
    s->total += n;
    while (n) {
        size_t take = 128 - s->used < n ? 128 - s->used : n;
        memcpy(s->buf + s->used, p, take);
        s->used += take;
        p += take;
        n -= take;
        if (s->used == 128) {
            sha512_block(s, s->buf);
            s->used = 0;
        }
    }
}

static void sha512_end(sha512 *s, uint8_t out[64])
{
    uint64_t bits = s->total * 8;
    uint8_t one = 0x80, zero = 0, len[16];
    int i;
    sha512_add(s, &one, 1);
    while (s->used != 112) sha512_add(s, &zero, 1);
    memset(len, 0, 8);
    for (i = 0; i < 8; i++) len[8 + i] = (uint8_t)(bits >> (56 - 8 * i));
    sha512_add(s, len, 16);
    for (i = 0; i < 64; i++) out[i] = (uint8_t)(s->h[i / 8] >> (56 - 8 * (i % 8)));
}

/* Base64 as BlackBerry's manifests have it: the URL alphabet, no padding (url = 1), or the usual one (url = 0). */
static void base64(const uint8_t *p, size_t n, char *out, bool url)
{
    const char *abc = url ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                          : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t i, o = 0;
    for (i = 0; i + 2 < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16 | (uint32_t)p[i + 1] << 8 | p[i + 2];
        out[o++] = abc[v >> 18]; out[o++] = abc[(v >> 12) & 63]; out[o++] = abc[(v >> 6) & 63]; out[o++] = abc[v & 63];
    }
    if (n - i == 1) {
        uint32_t v = (uint32_t)p[i] << 16;
        out[o++] = abc[v >> 18]; out[o++] = abc[(v >> 12) & 63];
    } else if (n - i == 2) {
        uint32_t v = (uint32_t)p[i] << 16 | (uint32_t)p[i + 1] << 8;
        out[o++] = abc[v >> 18]; out[o++] = abc[(v >> 12) & 63]; out[o++] = abc[(v >> 6) & 63];
    }
    out[o] = 0;
}

/* -------------------------------------------------------------------------------------------------------------- BAR */

/* Java's String.hashCode, which BlackBerry's packager makes a development-mode Package-Id of. */
static uint32_t java_hash(const char *s)
{
    uint32_t h = 0;
    while (*s) h = 31 * h + (unsigned char)*s++;
    return h;
}

/* "test" and the base64 of the text padded with spaces to 17 bytes: the packager's ids of an author and a version. */
static void test_id(const char *text, char *out)
{
    char padded[64];
    snprintf(padded, sizeof(padded), "%-17s", text);
    strcpy(out, "test");
    base64((const uint8_t *)padded, strlen(padded), out + 4, true);
}

/* testDev_ + the id's last 11 characters, dots made '_', + its hash in hex, '_' to 27 characters (what the packager makes). */
static void package_id(const char *id, char *out)
{
    char flat[256], *tail;
    size_t n, i;
    snprintf(flat, sizeof(flat), "%s", id);
    for (i = 0; flat[i]; i++) if (flat[i] == '.') flat[i] = '_';
    n = strlen(flat);
    tail = flat + (n > 11 ? n - 11 : 0);
    snprintf(out, 64, "testDev_%s%x", tail, java_hash(id));
    while (strlen(out) < 27) strcat(out, "_");
}

/* A version as BB10 has them: up to three numbers of the app's own, and the build, 1. */
static void bar_version(const char *v, char *out)
{
    unsigned num[3] = { 0, 0, 0 };
    int k = 0;
    bool any = false;
    const char *p = v;
    while (*p && k < 3) {
        if (*p >= '0' && *p <= '9') {
            unsigned long x = strtoul(p, (char **)&p, 10);
            num[k++] = x > 999 ? 999 : (unsigned)x;
            any = true;
            while (*p && !(*p >= '0' && *p <= '9') && *p != '.') p++;
            if (*p == '.') p++;
            else break;
        } else p++;
    }
    if (!any) num[0] = 1;
    sprintf(out, "%u.%u.%u.1", num[0], num[1], num[2]);
}

static void xml_escape(const char *s, char *out, size_t cap)
{
    size_t o = 0;
    for (; *s && o + 7 < cap; s++) {
        const char *r = *s == '&' ? "&amp;" : *s == '<' ? "&lt;" : *s == '>' ? "&gt;" : *s == '"' ? "&quot;" : NULL;
        if (r) { strcpy(out + o, r); o += strlen(r); }
        else out[o++] = *s;
    }
    out[o] = 0;
}

static void digest_line(char *m, size_t cap, const char *name, const uint8_t *data, size_t size, const char *type)
{
    sha512 s;
    uint8_t d[64];
    char b[100];
    sha512_init(&s);
    sha512_add(&s, data, size);
    sha512_end(&s, d);
    base64(d, 64, b, true);
    snprintf(m + strlen(m), cap - strlen(m), "Archive-Asset-Name: %s\nArchive-Asset-SHA-512-Digest: %s\n%s%s%s\n", name, b,
             type ? "Archive-Asset-Type: " : "", type ? type : "", type ? "\n" : "");
}

static int tool_bar(int argc, char **argv)
{
    const char *out, *id, *label, *version, *icon_path, *player_path, *asks = "";
    char ver[64], pid[64], author_id[64], ver_id[64], args[4096] = "", esc_label[512], *descriptor, *manifest;
    uint8_t *player = NULL, *icon = NULL;
    size_t player_n = 0, icon_n = 0;
    zip_out z;
    int i, first = 8;
    bool ok, rests = false, sideways = false, form_only;
    uLong form;
    if (argc < 8) {
        fprintf(stderr, "bar <out.bar> <id> <label> <version> <icon.png> <player> [--rests] [--sideways] [--asks <permission,...>] <arg>...\n");
        return 2;
    }
    /*
     * <out.bar> "-": no package is made, only its form is said -- a sum of all that is in it but the player and what names it. Where an app was installed from a package of the same
     * form, another Megler's player put into it (player-put) makes of it what this package would.
     */
    out = argv[2]; id = argv[3]; label = argv[4]; version = argv[5]; icon_path = argv[6]; player_path = argv[7];
    form_only = !strcmp(out, "-");
    /*
     * --rests: the app "rests" in the background (the setting megler.background, "rest", as on W10M): its BAR asks no
     * run_when_backgrounded, so that BlackBerry 10 stops it while it is out of sight and starts it again as it comes back
     * -- its sound too. Without it the app keeps running out of sight: its messages arrive, its downloads go on.
     */
    if (argc > first && !strcmp(argv[first], "--rests")) {
        rests = true;
        first++;
    }
    /* --sideways: the app's first activity asks for landscape (the report's "orientation"): the navigator starts it so. */
    if (argc > first && !strcmp(argv[first], "--sideways")) {
        sideways = true;
        first++;
    }
    /* --asks: more of BlackBerry 10's permissions, for what of the phone's this app may have of Android's (text messages, calls). */
    if (argc > first + 1 && !strcmp(argv[first], "--asks")) {
        asks = argv[first + 1];
        first += 2;
    }
    for (i = first; i < argc; i++) {
        if (strlen(args) + strlen(argv[i]) + 2 >= sizeof(args)) break;
        strcat(args, " ");
        strcat(args, argv[i]);
    }
    player = form_only ? (uint8_t *)calloc(1, 1) : read_all(player_path, &player_n);
    icon = read_all(icon_path, &icon_n);
    if (!player) { fprintf(stderr, "cannot read %s\n", player_path); return 1; }
    bar_version(version, ver);
    package_id(id, pid);
    test_id("Megler", author_id);
    test_id(ver, ver_id);
    xml_escape(label, esc_label, sizeof(esc_label));

    descriptor = (char *)malloc(16384);
    manifest = (char *)malloc(16384);
    snprintf(descriptor, 16384,
             "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
             "<qnx xmlns=\"http://www.qnx.com/schemas/application/1.0\">\n"
             "  <id>%s</id>\n  <name>%s</name>\n  <versionNumber>%s</versionNumber>\n"
             "  <description>%s, an Android app run by Megler</description>\n  <author>Megler</author>\n"
             "  <asset path=\"megler-player\" entry=\"true\" type=\"Qnx/Elf\">megler-player</asset>\n"
             "  <asset path=\"icon.png\">icon.png</asset>\n"
             "  <invoke-target id=\"%s.open\"><invoke-target-type>application</invoke-target-type>"
             "<filter><action>bb.action.OPEN</action><mime-type>application/x-megler</mime-type></filter>"
             "<filter><action>bb.action.OPEN</action><mime-type>application/vnd.megler.fcm</mime-type></filter></invoke-target>\n"
             "  <invoke-target id=\"%s.background\"><invoke-target-type>card.previewer</invoke-target-type>"
             "<filter><action>bb.action.OPEN</action><mime-type>application/x-megler-background</mime-type></filter></invoke-target>\n"
             "</qnx>\n",
             id, esc_label, ver, esc_label, id, id);
    snprintf(manifest, 16384,
             "Archive-Manifest-Version: 1.5\nArchive-Created-By: Megler %s\n\n"
             "Package-Type: application\nPackage-Author: Megler\nPackage-Author-Id: %s\nPackage-Name: %s\nPackage-Id: %s\n"
             "Package-Version: %s\nPackage-Version-Id: %s\nPackage-Architecture: armle-v7\n\n"
             "Application-Name: %s\nApplication-Id: %s\nApplication-Description: %s, an Android app run by Megler\n"
             "Application-Version: %s\nApplication-Version-Id: %s\nApplication-Requires-System: BlackBerry 10/10.0.9.0\n"
             "Application-Development-Mode: true\n\n"
             "Entry-Point-Name: %s\nEntry-Point-Key: e1\nEntry-Point: app/native/megler-player%s\nEntry-Point-Type: Qnx/Elf\nEntry-Point-Orientation: %s\n"
             "%s"
             "Entry-Point-User-Actions: access_shared,access_internet,record_audio,use_camera,access_location_services,read_device_identifying_information,%saccess_wifi_public,post_notification,set_audio_volume%s%s\n"
             "Entry-Point-System-Actions: run_native\n\n"
             "Invoke-Target-Key: %s.open\nInvoke-Target-Entry-Point-Ref: e1\nInvoke-Target-Type: application\n"
             "Invoke-Target-Filter: actions=bb.action.OPEN;types=application/x-megler,application/vnd.megler.fcm;\n\n"
             /* (the app started out of sight for another app's request, as a child card of that app's: player.c) */
             "Invoke-Target-Key: %s.background\nInvoke-Target-Entry-Point-Ref: e1\nInvoke-Target-Type: card.previewer\n"
             "Invoke-Target-Filter: actions=bb.action.OPEN;types=application/x-megler-background;\n\n",
             megler_version(), author_id, id, pid, ver, ver_id, label, pid, label, ver, ver_id, label, args, sideways ? "landscape" : "auto",
             icon ? "Entry-Point-Icon: native/icon.png\n" : "", rests ? "" : "run_when_backgrounded,", asks[0] ? "," : "", asks, id, id);
    {
        const char *rest = strstr(manifest, "Package-Type:");      /* (past the line that says which Megler made it) */
        form = crc32(0, (const Bytef *)rest, (uInt)strlen(rest));
        form = crc32(form, (const Bytef *)descriptor, (uInt)strlen(descriptor));
        if (icon) form = crc32(form, icon, (uInt)icon_n);
        printf("form: %08lx\n", (unsigned long)form);
        if (form_only) {
            free(player);
            free(icon);
            free(descriptor);
            free(manifest);
            return 0;
        }
    }
    digest_line(manifest, 16384, "native/bar-descriptor.xml", (const uint8_t *)descriptor, strlen(descriptor), NULL);
    strcat(manifest, "\n");
    digest_line(manifest, 16384, "native/megler-player", player, player_n, "Qnx/Elf");
    if (icon) {
        strcat(manifest, "\n");
        digest_line(manifest, 16384, "native/icon.png", icon, icon_n, NULL);
    }

    memset(&z, 0, sizeof(z));
    z.f = fopen(out, "wb");
    if (!z.f) { fprintf(stderr, "cannot write %s (errno %d)\n", out, errno); return 1; }
    zip_add(&z, "META-INF/MANIFEST.MF", (const uint8_t *)manifest, strlen(manifest));
    zip_add(&z, "native/bar-descriptor.xml", (const uint8_t *)descriptor, strlen(descriptor));
    zip_add(&z, "native/megler-player", player, player_n);
    if (icon) zip_add(&z, "native/icon.png", icon, icon_n);
    ok = zip_finish(&z);
    ok = fclose(z.f) == 0 && ok;
    printf("bar: %s %s %s %s\n", ok ? "made" : "FAILED", out, id, pid);
    free(player);
    free(icon);
    free(descriptor);
    free(manifest);
    return ok ? 0 : 1;
}

/* ------------------------------------------------------------------------------------------------------------- root */

static int tool_root(const char *script)
{
    static char out[8192];
    const char *how = NULL;
    bool ok = root_run(script, out, sizeof(out), &how);
    fputs(out, stdout);
    if (!ok) fputc('\n', stdout);
    return ok ? 0 : 1;
}

bool player_root(const char *script)
{
    return root_run(script, NULL, 0, NULL);
}

/* (BlackBerry 10 has no cmp.) */
static int tool_same(const char *a, const char *b)
{
    const int fa = open(a, O_RDONLY), fb = open(b, O_RDONLY);
    const size_t some = 256u << 10;
    char *p = (char *)malloc(some * 2);
    struct stat sa, sb;
    off_t left;
    int r = 1;
    if (fa >= 0 && fb >= 0 && p && fstat(fa, &sa) == 0 && fstat(fb, &sb) == 0 && sa.st_size == sb.st_size) {
        if (sa.st_dev == sb.st_dev && sa.st_ino == sb.st_ino) r = 2;
        else {
            for (left = sa.st_size; left > 0; left -= (off_t)some) {
                const size_t n = left < (off_t)some ? (size_t)left : some;
                if (read(fa, p, n) != (ssize_t)n || read(fb, p + some, n) != (ssize_t)n || memcmp(p, p + some, n)) break;
            }
            r = left > 0;
        }
    }
    if (fa >= 0) close(fa);
    if (fb >= 0) close(fb);
    free(p);
    return r;
}

static int tool_root_check(void)
{
    static char out[8192];
    const char *how = NULL;
    int i;
    printf("uid %d euid %d\n", (int)getuid(), (int)geteuid());
    for (i = 0; ROOT_HELPERS[i]; i++) {
        struct stat st;
        if (stat(ROOT_HELPERS[i], &st) == 0)
            printf("helper %s mode %o uid %d gid %d%s\n", ROOT_HELPERS[i], (unsigned)st.st_mode & 07777, (int)st.st_uid, (int)st.st_gid,
                   access(ROOT_HELPERS[i], X_OK) == 0 ? " (may run)" : " (may not run)");
    }
    if (root_run("touch /pps/system/installer/upd/current/.megler-probe && rm /pps/system/installer/upd/current/.megler-probe && echo installer-writable",
                 out, sizeof(out), &how)) {
        printf("root: yes, by %s\n%s", how, out);
        return 0;
    }
    printf("root: no\n%s\n", out);
    return 1;
}

/*
 * The Application Installer's job, as root: the BAR where the installer may read it (a second name of the same file, as both are of one file
 * system; a copy where that is refused: Megler's own is 190 MB of flash), the job written, its result. An app's 9 MB take it 2 to 15 s, Megler's
 * own a minute and a half, and a phone that computes much longer: a minute was the limit, and one that went on after it was said to have
 * failed, without a word why.
 */
static int tool_install(const char *bar)
{
    char script[4096], name[256];
    const char *base = strrchr(bar, '/') ? strrchr(bar, '/') + 1 : bar;
    snprintf(name, sizeof(name), "%s", base);
    snprintf(script, sizeof(script),
             "[ '%s' -ef '/var/rootdata/%s' ] || { rm -f '/var/rootdata/%s'; ln '%s' '/var/rootdata/%s' 2>/dev/null; } || cp '%s' '/var/rootdata/%s' || exit 1\n"
             "JF=/pps/system/installer/upd/current/job.%s\n"
             "echo 'action::install' > $JF; echo 'package_location::/var/rootdata/%s' >> $JF; echo 'extras::' >> $JF; chmod 666 $JF\n"
             "i=0; while [ $i -lt 900 ]; do sleep 1; i=$((i+1)); grep -q 'result::' $JF && break; done\n"
             "grep -E 'result|error' $JF || echo \"error: the phone's installer has not answered for a quarter of an hour\"; rm -f '/var/rootdata/%s'\n",
             bar, name, name, bar, name, bar, name, name, name, name);
    return tool_root(script);
}

/*
 * player-put <id> <player>: this Megler's player in place of the one an installed app has, as the package's own file is there: its owner, its group, all may run it. Under a new
 * name first, so an app that runs goes on with the one it has. (BlackBerry 10 does not look at an installed program's sum as it starts it.) 24 apps are updated in the time one
 * took to be installed anew: 7 to 10 minutes of the phone's installer, of its flash and of its heat (the Leap, 2026-12-27). And as another name of the one file where all may run that: 25 copies were 213 MB, and each app
 * that runs beside another had the program's 6 MB in the phone's memory for itself.
 */
static int tool_player_put(const char *id, const char *player)
{
    char script[4096];
    snprintf(script, sizeof(script),
             "D=$(ls -d /apps/%s.testDev_*/native 2>/dev/null | sed -n 1p)\n"
             "[ -n \"$D\" ] && [ -f $D/megler-player ] || { echo 'error: %s is not installed'; exit 1; }\n"
             "if [ ! $D/megler-player -ef '%s' ]; then\n"
             "set -- $(ls -ln $D/megler-player); O=$3:$4; ONE=\n"
             /* (Another name each time: a file that was renamed may be found by the name it had, megler-lib.sh, android-root, and what was written to it went into the program that runs.) */
             "N=$D/megler-player.$$; rm -f $D/megler-player.new\n"
             "case $(ls -l '%s') in -??x??xr-x*) ln '%s' $N 2>/dev/null && ONE=1 ;; esac\n"
             "[ -n \"$ONE\" ] || { cp '%s' $N && chown $O $N && chmod 755 $N; } || { rm -f $N; echo 'error: the player could not be put there'; exit 1; }\n"
             "mv -f $N $D/megler-player || { rm -f $N; echo 'error: the player could not be put there'; exit 1; }\n"
             /* (Where both are names of one file, that leaves both.) */
             "rm -f $N\n"
             "fi\n"
             "echo 'result::success'\n",
             id, id, player, player, player, player);
    return tool_root(script);
}

/*
 * players-put <player>: this Megler's player for every app at once, as player-put has it for one, in the moment that the Android root is changed for the one it goes with (megler-lib.sh, android-root). The apps are gone
 * through one by one after that, a second or two each, and an app opened meanwhile had the player before on the new root.
 */
static int tool_players_put(const char *player)
{
    char script[2048];
    snprintf(script, sizeof(script),
             "P='%s'; n=0\n"
             "case $(ls -l \"$P\") in -??x??xr-x*) ;; *) P= ;; esac\n"
             "for D in /apps/megler.*.testDev_*/native; do\n"
             "  [ -n \"$P\" ] && [ -f $D/megler-player ] && [ ! $D/megler-player -ef \"$P\" ] || continue\n"
             "  N=$D/megler-player.$$; ln \"$P\" $N 2>/dev/null && mv -f $N $D/megler-player && n=$((n+1)); rm -f $N\n"
             "done\n"
             "echo \"the players of $n apps are this Megler's\"\n",
             player);
    return tool_root(script);
}

/*
 * put-in-place <folder> <package's folder>: the files of a newer Megler that update.c made in `folder`, by its files.txt, in the place of those that BlackBerry 10's installer put there, as they are: their owner, their
 * group, their rights. Each goes there at once, by its name. One that is there already is in the folder no more: what is ended half way is gone on with by asking again (the library, at its start),
 * and until its end the program and its version are the ones before.
 */
static int tool_put(const char *from, const char *package)
{
    char script[4096];
    snprintf(script, sizeof(script),
             "F='%s'; D='%s'\n"
             "[ -f \"$F/files.txt\" ] && [ -f \"$D/native/version.txt\" ] || { echo 'error: nothing is there to be put in place'; exit 1; }\n"
             "set -- $(ls -ln \"$D/native/version.txt\"); O=$3:$4\n"
             /* (Their rights they have by now. The owner of all at once: a program started for each file is a hundredth of a second or two.) */
             "[ ! -d \"$F/native\" ] || chown -R $O \"$F/native\"; [ ! -d \"$F/META-INF\" ] || chown -R $O \"$F/META-INF\"\n"
             "folder() { [ -d \"$1\" ] || { folder \"${1%%/*}\" && mkdir \"$1\" && chown $O \"$1\" && chmod 770 \"$1\"; }; }\n"
             "while read -r what a b; do\n"
             "  case $what in\n"
             "    file) [ -f \"$F/$b\" ] || continue\n"
             "      folder \"$D/${b%%/*}\"\n"
             "      mv -f \"$F/$b\" \"$D/$b\" || { echo \"error: $b could not be put in place\"; exit 1; } ;;\n"
             "    gone) rm -f \"$D/$a\" ;;\n"
             "  esac\n"
             "done < \"$F/files.txt\"\n"
             "sync\n"
             "echo 'result::success'\n",
             from, package);
    return tool_root(script);
}

static int tool_uninstall(const char *id)
{
    char script[2048];
    snprintf(script, sizeof(script),
             "for P in $(cat /pps/system/installer/registeredapps/applications | grep '^%s\\.' | sed 's/^[^:]*:://; s/,.*//'); do "
             "JF=/pps/system/installer/upd/current/job.un.$P; echo 'action::uninstall' > $JF; echo \"package_id::$P\" >> $JF; "
             "echo 'extras::' >> $JF; chmod 666 $JF; i=0; while [ $i -lt 120 ]; do sleep 1; i=$((i+1)); grep -q 'result::' $JF && break; done; "
             "echo $P; grep result $JF; done\n",
             id);
    return tool_root(script);
}

/* (3: the phone has no such app. Its user takes one off the home screen by the phone's own way, which tells Megler nothing.) */
static int tool_launch(const char *id)
{
    static char out[8192];
    char script[2048];
    bool ran;
    snprintf(script, sizeof(script),
             "A=$(cat /pps/system/installer/registeredapps/applications | grep '^%s\\.' | sed 's/::.*//' | sed -n 1p)\n"
             "if [ -n \"$A\" ]; then print \"msg::launchApp\\ndat::$A\\nid::megler\" > /pps/system/navigator/control; echo started $A\n"
             "else echo 'not installed: %s'; fi\n",
             id, id);
    ran = root_run(script, out, sizeof(out), NULL);
    fputs(out, stdout);
    if (!ran) fputc('\n', stdout);
    return !ran ? 1 : strstr(out, "not installed: ") ? 3 : 0;
}

/* -------------------------------------------------------------------------------------------------- screen and touch */

/* shot <out> [display]: the screen; with "display", the display itself as the display manager reads it, the system's own
   dialogs over the apps included (BPS's screen capture leaves those out: a permission dialog is not in it). */
static int tool_shot(const char *out, bool display)
{
    screen_context_t ctx;
    screen_display_t *displays;
    screen_pixmap_t pix;
    screen_buffer_t buf;
    int n = 0, size[2] = { 720, 1280 }, fmt = SCREEN_FORMAT_RGBA8888, usage = SCREEN_USAGE_READ | SCREEN_USAGE_NATIVE, stride = 0;
    void *pixels = NULL;
    /* BPS's own screen capture first (it asks no context of its own) ... */
    if (!display && bps_initialize() == BPS_SUCCESS) {
        screencapture_result_t *r = NULL;
        char png[1100];
        snprintf(png, sizeof(png), "%s.png", out);
        if (screencapture_grab(png, SCREENCAPTURE_FORMAT_PNG, &r) == BPS_SUCCESS && r && screencapture_result_get_error_code(r) == 0) {
            printf("shot: %s\n", screencapture_result_get_filename(r));
            screencapture_destroy_result(r);
            return 0;
        }
        if (r) {
            player_log("screencapture: %s", screencapture_result_get_error_message(r) ? screencapture_result_get_error_message(r) : "?");
            screencapture_destroy_result(r);
        }
    }
    /* ... then the display read as the display manager may (root). */
    if (screen_create_context(&ctx, SCREEN_DISPLAY_MANAGER_CONTEXT) != 0) {
        printf("shot: no display manager context (errno %d)\n", errno);
        return 1;
    }
    screen_get_context_property_iv(ctx, SCREEN_PROPERTY_DISPLAY_COUNT, &n);
    if (n < 1) { printf("shot: no display\n"); return 1; }
    displays = (screen_display_t *)calloc((size_t)n, sizeof(*displays));
    screen_get_context_property_pv(ctx, SCREEN_PROPERTY_DISPLAYS, (void **)displays);
    screen_get_display_property_iv(displays[0], SCREEN_PROPERTY_SIZE, size);
    if (screen_create_pixmap(&pix, ctx) != 0) { printf("shot: no pixmap (errno %d)\n", errno); return 1; }
    screen_set_pixmap_property_iv(pix, SCREEN_PROPERTY_FORMAT, &fmt);
    screen_set_pixmap_property_iv(pix, SCREEN_PROPERTY_USAGE, &usage);
    screen_set_pixmap_property_iv(pix, SCREEN_PROPERTY_BUFFER_SIZE, size);
    if (screen_create_pixmap_buffer(pix) != 0) { printf("shot: no pixmap buffer (errno %d)\n", errno); return 1; }
    screen_get_pixmap_property_pv(pix, SCREEN_PROPERTY_RENDER_BUFFERS, (void **)&buf);
    screen_get_buffer_property_pv(buf, SCREEN_PROPERTY_POINTER, &pixels);
    screen_get_buffer_property_iv(buf, SCREEN_PROPERTY_STRIDE, &stride);
    if (screen_read_display(displays[0], buf, 0, NULL, 0) != 0) { printf("shot: screen_read_display failed (errno %d)\n", errno); return 1; }
    if (!mg_gfx_write_bmp(out, pixels, size[0], size[1], stride)) { printf("shot: cannot write %s\n", out); return 1; }
    printf("shot: %s %dx%d\n", out, size[0], size[1]);
    return 0;
}

static screen_context_t g_input_ctx;
static screen_display_t g_input_display;

static bool input_open(void)
{
    screen_display_t *displays;
    int n = 0;
    if (g_input_ctx) return true;
    if (screen_create_context(&g_input_ctx, SCREEN_INPUT_PROVIDER_CONTEXT) != 0) {
        printf("touch: no input provider context (errno %d)\n", errno);
        g_input_ctx = NULL;
        return false;
    }
    screen_get_context_property_iv(g_input_ctx, SCREEN_PROPERTY_DISPLAY_COUNT, &n);
    if (n < 1) return false;
    displays = (screen_display_t *)calloc((size_t)n, sizeof(*displays));
    screen_get_context_property_pv(g_input_ctx, SCREEN_PROPERTY_DISPLAYS, (void **)displays);
    g_input_display = displays[0];
    free(displays);
    return true;
}

static bool inject_touch(int type, int x, int y)
{
    screen_event_t ev;
    int pos[2] = { x, y }, id = 0, pressure = 1;
    long long ts;
    struct timespec t;
    if (screen_create_event(&ev) != 0) return false;
    clock_gettime(CLOCK_MONOTONIC, &t);
    ts = (long long)t.tv_sec * 1000000000LL + t.tv_nsec;
    screen_set_event_property_iv(ev, SCREEN_PROPERTY_TYPE, &type);
    screen_set_event_property_iv(ev, SCREEN_PROPERTY_TOUCH_ID, &id);
    screen_set_event_property_iv(ev, SCREEN_PROPERTY_POSITION, pos);
    screen_set_event_property_iv(ev, SCREEN_PROPERTY_SOURCE_POSITION, pos);
    screen_set_event_property_iv(ev, SCREEN_PROPERTY_TOUCH_PRESSURE, &pressure);
    screen_set_event_property_llv(ev, SCREEN_PROPERTY_TIMESTAMP, &ts);
    if (screen_inject_event(g_input_display, ev) != 0) {
        printf("touch: screen_inject_event failed (errno %d)\n", errno);
        screen_destroy_event(ev);
        return false;
    }
    screen_destroy_event(ev);
    return true;
}

/*
 * What is not a finger, as if the phone had it (input.c): mouse <x> <y> <buttons> [wheel]: a mouse there, its buttons (1 left, 2 middle, 4 right);
 * pad <buttons> [lx ly [rx ry]]: a game controller's buttons (SCREEN_*_GAME_BUTTON's bits) and sticks (-128 to 127);
 * key <cap> [mods]: a key, pressed and let go of, by what is on it (a letter, or a number), with KEYMOD_*'s bits.
 */
static int tool_input(int argc, char **argv)
{
    const char *what = argv[1];
    int v[6] = { 0, 0, 0, 0, 0, 0 }, i, k, type;
    if (!input_open()) return 1;
    for (i = 0; i < 6 && i + 2 < argc; i++) v[i] = argv[i + 2][0] >= 'a' && argv[i + 2][0] <= 'z' ? argv[i + 2][0] : atoi(argv[i + 2]);
    type = !strcmp(what, "mouse") ? SCREEN_EVENT_POINTER : !strcmp(what, "pad") ? SCREEN_EVENT_GAMEPAD : SCREEN_EVENT_KEYBOARD;
    for (k = 0; k < (type == SCREEN_EVENT_KEYBOARD ? 2 : 1); k++) {
        screen_event_t ev;
        int r;
        if (screen_create_event(&ev) != 0) return 1;
        screen_set_event_property_iv(ev, SCREEN_PROPERTY_TYPE, &type);
        if (type == SCREEN_EVENT_POINTER) {
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_POSITION, v);
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_SOURCE_POSITION, v);
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_BUTTONS, &v[2]);
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_MOUSE_WHEEL, &v[3]);
        } else if (type == SCREEN_EVENT_GAMEPAD) {
            int left[3] = { v[1], v[2], 0 }, right[3] = { v[3], v[4], 0 };
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_BUTTONS, &v[0]);
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_ANALOG0, left);
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_ANALOG1, right);
        } else {
            int flags = (k ? 0 : KEY_DOWN) | KEY_SYM_VALID | KEY_CAP_VALID;
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_KEY_FLAGS, &flags);
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_KEY_SYM, &v[0]);
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_KEY_CAP, &v[0]);
            screen_set_event_property_iv(ev, SCREEN_PROPERTY_KEY_MODIFIERS, &v[1]);
        }
        r = screen_inject_event(g_input_display, ev);
        if (r != 0) printf("%s: screen_inject_event failed (errno %d)\n", what, errno);
        screen_destroy_event(ev);
        if (r != 0) return 1;
        usleep(60000);
    }
    return 0;
}

/* type <text>: the text typed into the app in front, a key at a time as the keyboard sends them (UTF-8; "\n" is Enter). */
static bool inject_key(int sym, bool down)
{
    screen_event_t ev;
    int type = SCREEN_EVENT_KEYBOARD, flags = (down ? KEY_DOWN : 0) | KEY_SYM_VALID | KEY_CAP_VALID;
    if (screen_create_event(&ev) != 0) return false;
    screen_set_event_property_iv(ev, SCREEN_PROPERTY_TYPE, &type);
    screen_set_event_property_iv(ev, SCREEN_PROPERTY_KEY_FLAGS, &flags);
    screen_set_event_property_iv(ev, SCREEN_PROPERTY_KEY_SYM, &sym);
    screen_set_event_property_iv(ev, SCREEN_PROPERTY_KEY_CAP, &sym);
    if (screen_inject_event(g_input_display, ev) != 0) {
        printf("type: screen_inject_event failed (errno %d)\n", errno);
        screen_destroy_event(ev);
        return false;
    }
    screen_destroy_event(ev);
    return true;
}

static int tool_type(const char *text)
{
    const unsigned char *p = (const unsigned char *)text;
    int n = 0;
    if (!input_open()) return 1;
    while (*p) {
        unsigned cp = *p++;
        if (cp == '\\' && *p == 'n') {
            p++;
            cp = KEYCODE_RETURN;
        } else if (cp >= 0xC0) {
            int more = cp >= 0xF0 ? 3 : cp >= 0xE0 ? 2 : 1;
            cp &= 0x3F >> more;
            while (more-- && (*p & 0xC0) == 0x80) cp = cp << 6 | (*p++ & 0x3F);
        }
        if (!inject_key((int)cp, true) || !inject_key((int)cp, false)) return 1;
        usleep(60000);
        n++;
    }
    printf("type: %d keys\n", n);
    return 0;
}

static int tool_media(const char *what)
{
    int r = BPS_FAILURE;
    if (bps_initialize() != BPS_SUCCESS) { printf("media: no BPS\n"); return 1; }
    if (!strcmp(what, "play")) r = mediacontroller_play();
    else if (!strcmp(what, "pause")) r = mediacontroller_pause();
    else if (!strcmp(what, "next")) r = mediacontroller_next_track();
    else if (!strcmp(what, "previous")) r = mediacontroller_previous_track();
    else if (!strcmp(what, "stop")) r = mediacontroller_stop();
    else if (!strcmp(what, "status")) {
        /* What a controller hears for three seconds: the active player's state and what it says plays. */
        time_t until = time(NULL) + 3;
        bps_event_t *ev;
        r = mediacontroller_request_events(0);
        while (r == BPS_SUCCESS && time(NULL) < until)
            if (bps_get_event(&ev, 500) == BPS_SUCCESS && ev && bps_event_get_domain(ev) == mediacontroller_get_domain()) {
                if (bps_event_get_code(ev) == MEDIACONTROLLER_STATE) printf("media: state %d\n", mediacontroller_event_get_state(ev));
                else if (bps_event_get_code(ev) == MEDIACONTROLLER_METADATA) {
                    const char *t = mediacontroller_event_get_metadata_track(ev), *a = mediacontroller_event_get_metadata_artist(ev),
                               *al = mediacontroller_event_get_metadata_album(ev), *art = mediacontroller_event_get_metadata_album_artwork(ev);
                    printf("media: \"%s\" by %s on %s, artwork %s, next %d previous %d, %d of %d ms\n", t ? t : "", a ? a : "", al ? al : "", art ? art : "none",
                           mediacontroller_event_get_next_enabled(ev), mediacontroller_event_get_previous_enabled(ev),
                           mediacontroller_event_get_metadata_position(ev), mediacontroller_event_get_metadata_duration(ev));
                } else printf("media: event %u\n", bps_event_get_code(ev));
            }
    }
    printf("media: %s %s\n", what, r == BPS_SUCCESS ? "sent" : "not sent");
    bps_shutdown();
    return r == BPS_SUCCESS ? 0 : 1;
}

static int tool_swipe(int x1, int y1, int x2, int y2, int ms)
{
    int steps = ms / 16 < 1 ? 1 : ms / 16, k;
    if (!input_open()) return 1;
    if (!inject_touch(SCREEN_EVENT_MTOUCH_TOUCH, x1, y1)) return 1;
    for (k = 1; k <= steps; k++) {
        usleep(ms > 0 ? 16000 : 80000);
        if (k < steps || x1 != x2 || y1 != y2) inject_touch(SCREEN_EVENT_MTOUCH_MOVE, x1 + (x2 - x1) * k / steps, y1 + (y2 - y1) * k / steps);
    }
    inject_touch(SCREEN_EVENT_MTOUCH_RELEASE, x2, y2);
    printf("touch: %d,%d to %d,%d in %d ms\n", x1, y1, x2, y2, ms);
    return 0;
}

/* ------------------------------------------------------------------------------------------------------------- core */

static int tool_report(const char *apk, const char *splits)
{
    char *r = splits ? megler_apk_report_splits(apk, splits) : megler_apk_report(apk);
    if (!r) { printf("{\"error\":\"%s\"}\n", megler_last_error() ? megler_last_error() : "unreadable"); return 1; }
    printf("%s\n", r);
    megler_free(r);
    return 0;
}

static int tool_icon(const char *apk, const char *out, const char *splits)
{
    uint8_t *data = NULL;
    size_t size = 0;
    FILE *f;
    bool ok = splits ? megler_apk_icon_splits(apk, splits, &data, &size) : megler_apk_icon(apk, &data, &size);
    if (!ok || !data) { printf("icon: none\n"); return 1; }
    f = fopen(out, "wb");
    ok = f && fwrite(data, 1, size, f) == size;
    if (f) ok = fclose(f) == 0 && ok;
    megler_free(data);
    printf("icon: %s %u bytes\n", ok ? out : "not written", (unsigned)size);
    return ok ? 0 : 1;
}

/* describe <apk> <out dir> [splits]: the app's activities and the services other apps may bind (activities.json,
   services.json), for the other apps of the phone (megler.PhoneApps: the apps folder's <package>/, megler-lib.sh). */
static int tool_describe(const char *apk, const char *out, const char *splits)
{
    bool ok = megler_apk_describe_activities(apk, splits, out);
    printf("describe: %s %s\n", apk, ok ? "described" : "not described");
    return ok ? 0 : 1;
}

/*
 * apps <Megler's shared folder>: the phone's apps as the Java apps see them (megler_run_config.apps_dir): apps/apps.txt, a line for each app on the home screen -- package,
 * launcher activity, label, version name, version code, by tabs --, its icon as <package>.png, and <package>/ (activities.json, services.json: tool_describe) with source.txt, which says
 * what APK that is of. The library's steps did it in the shell, some twenty programs started for each app: 9 to 18 s for 25 of them at each start of the library and after each
 * app installed, and 45 with Play Store beside it, which waited for the app it had handed over (the Leap, 2026-12-27).
 */
static char *file_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    char *b = NULL;
    long n;
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (n = ftell(f)) >= 0 && n < 4 << 20 && fseek(f, 0, SEEK_SET) == 0 && (b = (char *)malloc((size_t)n + 1)) != NULL) b[fread(b, 1, (size_t)n, f)] = 0;
    fclose(f);
    return b;
}

static bool text_file(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    bool ok = f && fwrite(text, 1, strlen(text), f) == strlen(text);
    if (f) ok = fclose(f) == 0 && ok;
    return ok;
}

/* The value of "key" in an APK's report (a JSON object on one line): a string's text, or a number's digits; the first of that name. Tabs and line ends, which part the fields, as blanks. */
static void report_value(const char *json, const char *key, char *out, size_t cap)
{
    char k[64];
    const char *p;
    size_t n = 0;
    out[0] = 0;
    snprintf(k, sizeof(k), "\"%s\":", key);
    if (!json || !(p = strstr(json, k))) return;
    p += strlen(k);
    if (*p != '"') {
        while (*p >= '0' && *p <= '9' && n + 1 < cap) out[n++] = *p++;
        out[n] = 0;
        return;
    }
    for (p++; *p && *p != '"' && n + 4 < cap; p++) {
        unsigned c = (unsigned char)*p;
        if (c == '\\' && p[1]) {
            p++;
            if (*p == 'u' && isxdigit((unsigned char)p[1]) && isxdigit((unsigned char)p[2]) && isxdigit((unsigned char)p[3]) && isxdigit((unsigned char)p[4])) {
                char x[5] = { p[1], p[2], p[3], p[4], 0 };
                c = (unsigned)strtoul(x, NULL, 16);
                p += 4;
                if (c >= 0x800) {
                    out[n++] = (char)(0xE0 | c >> 12);
                    out[n++] = (char)(0x80 | (c >> 6 & 0x3F));
                    out[n++] = (char)(0x80 | (c & 0x3F));
                    continue;
                }
                if (c >= 0x80) {
                    out[n++] = (char)(0xC0 | c >> 6);
                    out[n++] = (char)(0x80 | (c & 0x3F));
                    continue;
                }
            } else {
                c = *p == 'n' || *p == 't' || *p == 'r' ? ' ' : (unsigned char)*p;
            }
        }
        out[n++] = c == '\t' || c == '\n' || c == '\r' ? ' ' : (char)c;
    }
    out[n] = 0;
}

static bool file_copy_newer(const char *from, const char *to)
{
    struct stat a, b;
    FILE *in, *out;
    char buf[8192];
    size_t n;
    bool ok;
    if (stat(from, &a) != 0 || (stat(to, &b) == 0 && a.st_size == b.st_size && a.st_mtime <= b.st_mtime)) return true;
    in = fopen(from, "rb");
    out = in ? fopen(to, "wb") : NULL;
    ok = out != NULL;
    while (ok && (n = fread(buf, 1, sizeof(buf), in)) > 0) ok = fwrite(buf, 1, n, out) == n;
    if (in) fclose(in);
    if (out) ok = fclose(out) == 0 && ok;
    return ok;
}

static void folder_gone(const char *path)
{
    DIR *d = opendir(path);
    struct dirent *e;
    char p[1300];
    while (d && (e = readdir(d)) != NULL) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        snprintf(p, sizeof(p), "%s/%s", path, e->d_name);
        if (remove(p) != 0) folder_gone(p);
    }
    if (d) closedir(d);
    rmdir(path);
}

static int name_order(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int tool_apps(const char *shared)
{
    static char line[4096], label[512], activity[512], version[512], code[32], src[1400];
    char lib[600], apps[600], path[1300], made[1300], *names[2000];
    int n = 0, i, described = 0;
    struct dirent *e;
    DIR *d;
    FILE *list;
    snprintf(lib, sizeof(lib), "%s/library", shared);
    snprintf(apps, sizeof(apps), "%s/apps", shared);
    umask(002);                                  /* (the apps' processes and the library write there, each as itself) */
    mkdir(apps, 0775);
    snprintf(path, sizeof(path), "%s/installs", apps);
    mkdir(path, 0775);
    if (!(d = opendir(lib))) { printf("apps: no %s\n", lib); return 1; }
    while ((e = readdir(d)) != NULL && n < (int)(sizeof(names) / sizeof(*names))) {
        const size_t len = strlen(e->d_name);
        if (len > 5 && !strcmp(e->d_name + len - 5, ".home")) {
            names[n] = strdup(e->d_name);
            names[n++][len - 5] = 0;
        }
    }
    closedir(d);
    qsort(names, (size_t)n, sizeof(*names), name_order);
    snprintf(made, sizeof(made), "%s/apps.txt.new", apps);
    if (!(list = fopen(made, "wb"))) { printf("apps: %s cannot be written (errno %d)\n", made, errno); return 1; }
    for (i = 0; i < n; i++) {
        const char *ap = names[i];
        char apk[1100], splits[1110], to[1200], fresh[1210], *json, *was;
        struct stat st;
        snprintf(path, sizeof(path), "%s/%s.json", lib, ap);
        if (!(json = file_text(path))) continue;
        report_value(json, "label", label, sizeof(label));
        report_value(json, "activity", activity, sizeof(activity));
        report_value(json, "versionName", version, sizeof(version));
        report_value(json, "versionCode", code, sizeof(code));
        free(json);
        snprintf(line, sizeof(line), "%s\t%s\t%s\t%s\t%s\n", ap, activity, label[0] ? label : ap, version, code);
        fputs(line, list);
        snprintf(path, sizeof(path), "%s/%s.png", lib, ap);
        snprintf(to, sizeof(to), "%s/%s.png", apps, ap);
        file_copy_newer(path, to);
        snprintf(apk, sizeof(apk), "%s/apks/%s.apk", shared, ap);
        if (stat(apk, &st) != 0) continue;
        /* (A line each, as the core reads it: the description's form, the APK's path -- other_apk_base --, its size, its version.) */
        snprintf(src, sizeof(src), "description 5\n%s\n%lld\n%s\n", apk, (long long)st.st_size, code);
        snprintf(to, sizeof(to), "%s/%s", apps, ap);
        snprintf(path, sizeof(path), "%s/source.txt", to);
        was = file_text(path);
        snprintf(path, sizeof(path), "%s/activities.json", to);
        if (!was || strcmp(was, src) || stat(path, &st) != 0) {
            snprintf(fresh, sizeof(fresh), "%s~new", to);
            snprintf(splits, sizeof(splits), "%s.splits", apk);
            folder_gone(fresh);
            megler_apk_describe_activities(apk, stat(splits, &st) == 0 && S_ISDIR(st.st_mode) ? splits : NULL, fresh);
            snprintf(path, sizeof(path), "%s/activities.json", fresh);
            if (stat(path, &st) == 0) {
                snprintf(path, sizeof(path), "%s/source.txt", fresh);
                text_file(path, src);
                folder_gone(to);
                rename(fresh, to);
                described++;
            } else {
                folder_gone(fresh);
                printf("the activities of %s could not be read\n", ap);
            }
        }
        free(was);
    }
    if (fclose(list) != 0) { printf("apps: %s not written whole\n", made); return 1; }
    snprintf(path, sizeof(path), "%s/apps.txt", apps);
    if (rename(made, path) != 0) { printf("apps: %s not put in its place (errno %d)\n", path, errno); return 1; }
    printf("apps: %d on the home screen, %d of them described anew\n", n, described);
    while (n > 0) free(names[--n]);
    return 0;
}

static void MEGLER_CB unpack_progress(void *user, uint64_t done, uint64_t total)
{
    static int last = -1;
    int pct = total ? (int)(done * 100 / total) : 0;
    (void)user;
    if (pct / 5 != last) {
        last = pct / 5;
        printf("progress %d\n", pct);
        fflush(stdout);
    }
}

static int tool_unpack(char **argv)
{
    char *r = megler_bundle_unpack(argv[2], argv[3], argv[4], atoi(argv[5]), argv[6], unpack_progress, NULL);
    if (!r) { printf("{\"error\":\"%s\"}\n", megler_last_error() ? megler_last_error() : "not unpacked"); return 1; }
    printf("%s\n", r);
    megler_free(r);
    return 0;
}

static int tool_clear(const char *storage, const char *package, bool cache)
{
    static megler_config cfg;
    char data[1100];
    snprintf(data, sizeof(data), "%s/.megler-tool", storage);
    mkdir(data, 0755);
    cfg.data_dir = data;
    cfg.package_dir = data;
    cfg.storage_dir = storage;
    if (!megler_init(&cfg)) { printf("clear: megler_init failed\n"); return 1; }
    if (!(cache ? megler_ask_clear_cache(package) : megler_ask_clear_data(package))) { printf("clear: not asked\n"); return 1; }
    printf("clear: %s of %s at its next start\n", cache ? "cache" : "data", package);
    return 0;
}

/* open <package>: a Megler app opened in front, by its invoke target (megler.<package>.open), as the library opens one
   (the launcher's PPS starts an app behind the others, its window not shown). */
#include <bps/navigator_invoke.h>
static int tool_open(const char *package)
{
    navigator_invoke_invocation_t *inv = NULL;
    char target[600];
    int r;
    if (bps_initialize() != BPS_SUCCESS) { printf("open: no BPS\n"); return 1; }
    snprintf(target, sizeof(target), "megler.%s.open", package);
    navigator_invoke_invocation_create(&inv);
    navigator_invoke_invocation_set_target(inv, target);
    navigator_invoke_invocation_set_action(inv, "bb.action.OPEN");
    navigator_invoke_invocation_set_type(inv, "application/x-megler");
    r = navigator_invoke_invocation_send(inv);
    navigator_invoke_invocation_destroy(inv);
    printf("open: %s %s\n", target, r == BPS_SUCCESS ? "asked" : "refused");
    return r == BPS_SUCCESS ? 0 : 1;
}

/* (The core's own log, not said: the probe's and the ZIPs' answers are what these tools print.) */
static void MEGLER_CB quiet_log(int level, const char *line, void *user)
{
    (void)level;
    (void)line;
    (void)user;
}

static void MEGLER_CB probe_line(const char *line, void *user)
{
    (void)user;
    printf("%s\n", line);
}

/* Settings' Probe (the W10M shell's Checks): how Android code can run on this phone, measured (megler_probe), a line each. */
static int tool_probe(const char *storage)
{
    static megler_config cfg;
    char data[1100];
    snprintf(data, sizeof(data), "%s/.megler-tool", storage);
    mkdir(data, 0755);
    cfg.data_dir = data;
    cfg.package_dir = data;
    cfg.storage_dir = storage;
    cfg.log = quiet_log;
    if (!megler_init(&cfg)) { printf("probe: megler_init failed\n"); return 1; }
    printf("Megler %s, probe\n", megler_version());
    megler_probe(probe_line, NULL);
    return 0;
}

/* The core up with the shared storage, for the tools that write into an app's storage. */
static bool tool_core(const char *storage)
{
    static megler_config cfg;
    static char data[1100];
    snprintf(data, sizeof(data), "%s/.megler-tool", storage);
    mkdir(data, 0755);
    cfg.data_dir = data;
    cfg.package_dir = data;
    cfg.storage_dir = storage;
    cfg.log = quiet_log;
    return megler_init(&cfg);
}

static void MEGLER_CB zip_progress(void *user, uint64_t done, uint64_t total)
{
    static int said = -1;
    int pct = total ? (int)(done * 100 / total) : 0;
    (void)user;
    if (pct != said && pct % 5 == 0) {
        said = pct;
        printf("progress: %d\n", pct);
    }
}

/*
 * An app's page, Install Data from ZIP (megler_data_zip_install: its .obb into Android/obb/<package>, the rest into
 * Android/data/<package>/files, and its private files for the app to take as it next starts), Install ZIP to SD Card (megler_sdcard_zip_install: into /sdcard/<subdir> as the ZIP has
 * it), Remove from SD Card (megler_sdcard_installed, remove) -- the W10M shell's. The answer as the core says it, a JSON
 * line after "result: ".
 */
static int tool_zip(const char *what, const char *zip, const char *storage, const char *package, const char *subdir)
{
    char *r;
    if (!tool_core(storage)) { printf("error: megler_init failed\n"); return 1; }
    if (!strcmp(what, "data")) r = megler_data_zip_install(zip, storage, package, zip_progress, NULL);
    else if (!strcmp(what, "sdcard")) r = megler_sdcard_zip_install(zip, storage, package, subdir, zip_progress, NULL);
    else r = megler_sdcard_installed(storage, package, !strcmp(what, "remove"));
    if (!r) { printf("error: %s\n", megler_last_error() ? megler_last_error() : "nothing said"); return 1; }
    printf("result: %s\n", r);
    megler_free(r);
    return 0;
}

int player_tool(int argc, char **argv)
{
    const char *t = argc > 1 ? argv[1] : "";
    setvbuf(stdout, NULL, _IOLBF, 0);
    if (!strcmp(t, "open") && argc >= 3) return tool_open(argv[2]);
    if (!strcmp(t, "fetch") && argc >= 4) {
        const char *sum = argc > 4 && !strncmp(argv[4], "sha256:", 7) ? argv[4] + 7 : NULL;
        return player_fetch(argv[2], argv[3], sum, sum || argc < 5 ? NULL : argv[4]);
    }
    /* (update <url> <out> sha256:<sum> <size> <installed> [<folder for files in place, or -> [<authorities>]]) */
    if (!strcmp(t, "update") && argc >= 7)
        return player_update(argv[2], argv[3], !strncmp(argv[4], "sha256:", 7) && argv[4][7] ? argv[4] + 7 : NULL, atoll(argv[5]), argv[6], argc > 8 ? argv[8] : NULL,
                             argc > 7 && strcmp(argv[7], "-") ? argv[7] : NULL);
    if (!strcmp(t, "put-in-place") && argc >= 4) return tool_put(argv[2], argv[3]);
    if (!strcmp(t, "players-put") && argc >= 3) return tool_players_put(argv[2]);
    if (!strcmp(t, "untar") && argc >= 4) return player_untar(argv[2], argv[3], argc > 4 ? argv[4] : NULL);
    if (!strcmp(t, "links") && argc >= 5) return player_links(argv[2], argv[3], argv[4]);
    if (!strcmp(t, "root-update") && argc >= 6) return player_root_update(argv[2], argv[3], argv[4], argv[5]);
    if (!strcmp(t, "version")) { printf("%s\n", megler_version()); return 0; }
    if (!strcmp(t, "report") && argc >= 3) return tool_report(argv[2], argc > 3 ? argv[3] : NULL);
    if (!strcmp(t, "icon") && argc >= 4) return tool_icon(argv[2], argv[3], argc > 4 ? argv[4] : NULL);
    if (!strcmp(t, "describe") && argc >= 4) return tool_describe(argv[2], argv[3], argc > 4 ? argv[4] : NULL);
    if (!strcmp(t, "apps") && argc >= 3) return tool_apps(argv[2]);
    if (!strcmp(t, "unpack") && argc >= 7) return tool_unpack(argv);
    if (!strcmp(t, "bar")) return tool_bar(argc, argv);
    if (!strcmp(t, "root") && argc >= 3) return tool_root(argv[2]);
    if (!strcmp(t, "root-check")) return tool_root_check();
    if (!strcmp(t, "same") && argc >= 4) return tool_same(argv[2], argv[3]);
    if (!strcmp(t, "pack") && argc >= 5) return player_pack(argv[2], argv[3], argv + 4, argc - 4);
    if (!strcmp(t, "install") && argc >= 3) return tool_install(argv[2]);
    if (!strcmp(t, "player-put") && argc >= 4) return tool_player_put(argv[2], argv[3]);
    if (!strcmp(t, "uninstall") && argc >= 3) return tool_uninstall(argv[2]);
    if (!strcmp(t, "launch") && argc >= 3) return tool_launch(argv[2]);
    if (!strcmp(t, "probe") && argc >= 3) return tool_probe(argv[2]);
    if (!strcmp(t, "data-zip") && argc >= 5) return tool_zip("data", argv[2], argv[3], argv[4], NULL);
    if (!strcmp(t, "sdcard-zip") && argc >= 5) return tool_zip("sdcard", argv[2], argv[3], argv[4], argc > 5 ? argv[5] : "");
    if (!strcmp(t, "sdcard-installed") && argc >= 4) return tool_zip(argc > 4 && !strcmp(argv[4], "remove") ? "remove" : "list", NULL, argv[2], argv[3], NULL);
    if (!strcmp(t, "clear-data") && argc >= 4) return tool_clear(argv[2], argv[3], false);
    if (!strcmp(t, "clear-cache") && argc >= 4) return tool_clear(argv[2], argv[3], true);
    if (!strcmp(t, "shot") && argc >= 3) return tool_shot(argv[2], argc > 3 && !strcmp(argv[3], "display"));
    if (!strcmp(t, "tap") && argc >= 4) return tool_swipe(atoi(argv[2]), atoi(argv[3]), atoi(argv[2]), atoi(argv[3]), 0);
    if ((!strcmp(t, "mouse") || !strcmp(t, "pad") || !strcmp(t, "key")) && argc >= 3) return tool_input(argc, argv);
    if (!strcmp(t, "type") && argc >= 3) return tool_type(argv[2]);
    if (!strcmp(t, "media") && argc >= 3) return tool_media(argv[2]);
    if (!strcmp(t, "encode") && argc >= 6) return player_omxenc_try(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), argv[5]);
    if (!strcmp(t, "decode") && argc >= 3) return player_codec_try(argv[2]);
    if (!strcmp(t, "drawbench")) return player_drawbench();
    if (!strcmp(t, "swipe") && argc >= 7) return tool_swipe(atoi(argv[2]), atoi(argv[3]), atoi(argv[4]), atoi(argv[5]), atoi(argv[6]));
    fprintf(stderr, "megler-player --tool: report|icon|describe|apps|unpack|bar|root|root-check|install|player-put|uninstall|launch|clear-data|clear-cache|shot|tap|swipe|type|mouse|pad|key|media\n");
    return 2;
}
