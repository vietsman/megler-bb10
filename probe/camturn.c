/*
 * How a camera's viewfinder pictures lie: as its sensor has them, or upright already (CAMERA_IMGPROP_ROTATION). For each turn the camera has, and for none asked for,
 * what it says its sizes and its turn are, what its pictures say of themselves, and by how much its picture is the turned one of another setting: by the likeness of two
 * grids of 24x24 mean lights. With "photo", of a photo at each turn: its file's own width and height, and what it says of its turn. Numbers alone: no picture is kept, shown or written.
 *
 *   camturn [front] [photo]      in front of an unlocked phone's user (on -X aps=foreground), the phone lying still with something to see
 */
#include <camera/camera_api.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#define N 24
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static double g_grid[N][N];
static int g_seen, g_w, g_h, g_says;

static void picture(camera_handle_t h, camera_buffer_t *b, void *arg)
{
    static unsigned sum[N][N], many[N][N];
    int x, y, w, he;
    (void)h; (void)arg;
    if (b->frametype != CAMERA_FRAMETYPE_NV12) return;
    pthread_mutex_lock(&g_lock);
    if (++g_seen == 12) {
        w = g_w = (int)b->framedesc.nv12.width, he = g_h = (int)b->framedesc.nv12.height;
        g_says = (int)b->frameorientation;
        memset(sum, 0, sizeof(sum)), memset(many, 0, sizeof(many));
        for (y = 0; y < he; y += 2)
            for (x = 0; x < w; x += 2) sum[y * N / he][x * N / w] += b->framebuf[(size_t)y * b->framedesc.nv12.stride + x], many[y * N / he][x * N / w]++;
        for (y = 0; y < N; y++) for (x = 0; x < N; x++) g_grid[y][x] = many[y][x] ? (double)sum[y][x] / many[y][x] : 0;
    }
    pthread_mutex_unlock(&g_lock);
}
static void status(camera_handle_t h, camera_devstatus_t s, uint16_t e, void *arg) { (void)h; (void)s; (void)e; (void)arg; }

/* How like `b` is to `a` turned clockwise by 90 `q` times. */
static double like(double a[N][N], double b[N][N], int q)
{
    double ma = 0, mb = 0, ab = 0, aa = 0, bb = 0;
    int x, y;
    for (y = 0; y < N; y++) for (x = 0; x < N; x++) ma += a[y][x], mb += b[y][x];
    ma /= N * N, mb /= N * N;
    for (y = 0; y < N; y++)
        for (x = 0; x < N; x++) {
            const double p = (q == 0 ? a[y][x] : q == 1 ? a[N - 1 - x][y] : q == 2 ? a[N - 1 - y][N - 1 - x] : a[x][N - 1 - y]) - ma, r = b[y][x] - mb;
            ab += p * r, aa += p * p, bb += r * r;
        }
    return aa > 0 && bb > 0 ? ab / sqrt(aa * bb) : 0;
}

/* A photo's own size (its frame's head), and the Exif number for its turn; 0: none said. Nothing else of it is looked at. */
static void photo(camera_handle_t h, camera_buffer_t *b, void *arg)
{
    const unsigned char *p = b ? b->framebuf : NULL;
    size_t n = p && b->frametype == CAMERA_FRAMETYPE_JPEG ? (size_t)b->framedesc.jpeg.bufsize : 0, i = 2;
    int w = 0, he = 0, turn = 0;
    (void)h; (void)arg;
    while (i + 9 < n && p[i] == 0xFF) {
        const size_t len = (size_t)p[i + 2] << 8 | p[i + 3];
        if (p[i + 1] >= 0xC0 && p[i + 1] <= 0xC2) { he = p[i + 5] << 8 | p[i + 6], w = p[i + 7] << 8 | p[i + 8]; break; }
        if (p[i + 1] == 0xE1 && len > 20 && i + 2 + len < n && !memcmp(p + i + 4, "Exif", 4)) {
            const unsigned char *t = p + i + 10;
            const bool big = t[0] == 'M';
            const size_t at = big ? (size_t)t[4] << 24 | t[5] << 16 | t[6] << 8 | t[7] : (size_t)t[7] << 24 | t[6] << 16 | t[5] << 8 | t[4];
            int k, many = at + 2 < len ? (big ? t[at] << 8 | t[at + 1] : t[at + 1] << 8 | t[at]) : 0;
            for (k = 0; k < many && at + 2 + 12 * (size_t)k + 12 < len; k++) {
                const unsigned char *d = t + at + 2 + 12 * k;
                if ((big ? d[0] << 8 | d[1] : d[1] << 8 | d[0]) == 0x112) turn = big ? d[8] << 8 | d[9] : d[9] << 8 | d[8];
            }
        }
        i += 2 + len;
    }
    printf("  the photo: %dx%d, Exif's turn %d, each says %d\n", w, he, turn, b ? (int)b->frameorientation : -1);
}

static int photos(camera_handle_t h, camera_vfmode_t mode)
{
    camera_res_t res[64];
    unsigned n = 0, i;
    int k;
    camera_error_t e = camera_set_vf_mode(h, mode);
    printf("mode %d: %d\n", (int)mode, (int)e);
    camera_set_vf_property(h, CAMERA_IMGPROP_CREATEWINDOW, 0);
    if ((e = camera_start_viewfinder(h, NULL, NULL, NULL)) != CAMERA_EOK) { printf("viewfinder %d\n", (int)e); return 1; }
    if (camera_get_photo_output_resolutions(h, CAMERA_FRAMETYPE_JPEG, 64, &n, res) != CAMERA_EOK || !n) { printf("no photo sizes\n"); return 1; }
    if (n > 64) n = 64;
    for (i = 0; i < n; i++) printf(" %ux%u", res[i].width, res[i].height);
    printf(": its photo sizes\n");
    /* (All in one call, as camera.c has it: a turn of 0 in it is refused, and the size with it.) */
    for (i = 0; i < n && i < 2; i++)
        for (k = 0; k < 2; k++) {
            const camera_error_t r = k ? camera_set_photo_property(h, CAMERA_IMGPROP_FORMAT, CAMERA_FRAMETYPE_JPEG, CAMERA_IMGPROP_WIDTH, res[i].width, CAMERA_IMGPROP_HEIGHT, res[i].height, CAMERA_IMGPROP_JPEGQFACTOR, 90)
                                       : camera_set_photo_property(h, CAMERA_IMGPROP_FORMAT, CAMERA_FRAMETYPE_JPEG, CAMERA_IMGPROP_WIDTH, res[i].width, CAMERA_IMGPROP_HEIGHT, res[i].height, CAMERA_IMGPROP_ROTATION, 0, CAMERA_IMGPROP_JPEGQFACTOR, 90);
            camera_config_flash(h, CAMERA_FLASH_OFF);
            printf("%ux%u, %s (%d):\n", res[i].width, res[i].height, k ? "no turn" : "a turn of 0", (int)r);
            e = camera_take_photo(h, NULL, NULL, NULL, photo, NULL, true);
            if (e != CAMERA_EOK) printf("  no photo: %d\n", (int)e);
        }
    camera_stop_viewfinder(h);
    return 0;
}

int main(int argc, char **argv)
{
    const camera_unit_t unit = argc > 1 && !strcmp(argv[1], "front") ? CAMERA_UNIT_FRONT : CAMERA_UNIT_REAR;
    static double grid[5][N][N];
    bool have[5] = { false };
    static const int asked[5] = { -1, 0, 90, 180, 270 };
    uint32_t native = 999, n = 0, turns[16];
    bool any = false;
    camera_handle_t h;
    camera_res_t res[24];
    camera_error_t e;
    int k, q, i;
    if ((e = camera_open(unit, CAMERA_MODE_RW, &h)) != CAMERA_EOK) { printf("camera_open: %d\n", (int)e); return 1; }
    camera_get_native_orientation(h, &native);
    if (argc > 1 && !strcmp(argv[argc - 1], "photo")) {
        printf("%s camera: native orientation %u\n", unit == CAMERA_UNIT_FRONT ? "front" : "rear", native);
        k = photos(h, CAMERA_VFMODE_PHOTO) | photos(h, CAMERA_VFMODE_VIDEO_SNAPSHOT);
        camera_close(h);
        return k;
    }
    e = camera_set_vf_mode(h, CAMERA_VFMODE_VIDEO);
    printf("%s camera: native orientation %u, mode video %d\n", unit == CAMERA_UNIT_FRONT ? "front" : "rear", native, (int)e);
    if (camera_get_supported_vf_rotations(h, CAMERA_FRAMETYPE_NV12, 16, &n, turns, &any) == CAMERA_EOK) {
        printf("its turns:");
        for (i = 0; i < (int)n && i < 16; i++) printf(" %u", turns[i]);
        printf("\n");
    }
    n = 0;
    if (camera_get_supported_vf_resolutions(h, 24, &n, res) == CAMERA_EOK && n) printf("its sizes: %u, the first %ux%u\n", n, res[0].width, res[0].height);
    for (k = 0; k < 5; k++) {
        uint32_t turn = 999, w = 0, he = 0;
        int ms;
        const uint32_t a = n ? res[n / 2].width : 480, b = n ? res[n / 2].height : 640;
        camera_error_t t = CAMERA_EOK, z;
        /* (The size upright and the turn after it, as camera.c does: set after a turn, a front camera refused a size and a rear one took it the other way round.) */
        camera_set_vf_property(h, CAMERA_IMGPROP_ROTATION, 0);
        z = camera_set_vf_property(h, CAMERA_IMGPROP_CREATEWINDOW, 0, CAMERA_IMGPROP_FORMAT, CAMERA_FRAMETYPE_NV12, CAMERA_IMGPROP_WIDTH, a, CAMERA_IMGPROP_HEIGHT, b);
        if (asked[k] >= 0) t = camera_set_vf_property(h, CAMERA_IMGPROP_ROTATION, asked[k]);
        camera_get_vf_property(h, CAMERA_IMGPROP_ROTATION, &turn, CAMERA_IMGPROP_WIDTH, &w, CAMERA_IMGPROP_HEIGHT, &he);
        pthread_mutex_lock(&g_lock);
        g_seen = 0;
        pthread_mutex_unlock(&g_lock);
        e = camera_start_viewfinder(h, picture, status, NULL);
        for (ms = 0; e == CAMERA_EOK && ms < 4000; ms += 50) {
            pthread_mutex_lock(&g_lock);
            i = g_seen;
            pthread_mutex_unlock(&g_lock);
            if (i >= 12) break;
            usleep(50000);
        }
        if (e == CAMERA_EOK) camera_stop_viewfinder(h);
        printf("turn asked %d (%d), size (%d): says turn %u, %ux%u; started %d, %d pictures, %dx%d, each says %d\n", asked[k], (int)t, (int)z, turn, w, he, (int)e, g_seen, g_w, g_h, g_says);
        if (e == CAMERA_EOK && g_seen >= 12) memcpy(grid[k], g_grid, sizeof(g_grid)), have[k] = true;
    }
    for (k = 1; k < 5; k++) {
        if (!have[0] || !have[k]) continue;
        printf("none asked -> %d: likeness turned by", asked[k]);
        for (q = 0; q < 4; q++) printf(" %d: %.2f", q * 90, like(grid[0], grid[k], q));
        printf("\n");
    }
    camera_close(h);
    return 0;
}
