/*
 * Drawing for a Java app's views (megler_gfx_host): the core's software stand-in (core/tests/mg_gfx_standin.c) for
 * shapes, paths, clips, bitmaps and image files, drawn into the bitmaps' own memory -- and text here, with FreeType
 * (BB10's libfreetype), in its place, as the contract's TEXT and TYPEFACES say:
 *
 *   - Faces: BB10's own, out of the phone's /usr/fonts/font_repository (k_bb10: Slate Pro and its condensed faces, Georgia,
 *     DejaVu Sans Mono, Arial, Times New Roman and the rest, by family, weight and slant), Android's own out of the root's
 *     fonts/ by their names (roboto, roboto-condensed, noto-serif, droid-sans-mono), and an app's font file from its bytes.
 *     The generic families are BB10's fontconfig's (sans-serif Slate Pro, serif Georgia, monospace DejaVu Sans Mono, fantasy
 *     Impact, cursive Comic Sans MS); a family it has no font of is Slate Pro. A weight or a slant the files lack is made:
 *     bold by stroking the outline, italic by the contract's skew.
 *   - Characters a face lacks: the phone's own fonts (/usr/fonts/font_repository: DejaVu, Chinese, Japanese, Korean,
 *     Arabic, Thai, Hebrew, India's writing), by the writing they are for.
 *   - A run is drawn as its glyphs' outlines, one path through the stand-in's draw_path: the matrix, the clip, the blend,
 *     the shader and the style (fill, stroke) apply to text as to shapes. The stand-in does not smooth edges.
 *   - Advances in font units, kept per glyph: measuring is what the framework does most.
 *   - Writing whose letters join, move or run right to left, and emoji of several characters: shaped by the phone's HarfBuzz (shape.c), the
 *     last of such runs kept. The rest, which is most, is a glyph a character, with no shaping asked.
 *   - Colour emoji: the pictures of Android's NotoColorEmoji.ttf, else of the phone's own, older and with fewer (emoji.c).
 *
 * Not done: kerning, text shadows.
 */
#include "player.h"
#include "smooth.h"
#include "text.h"
#include "../../core/tests/mg_gfx_standin.h"

#include <math.h>
#include <dirent.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <stdint.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H

static megler_gfx_host g_base;               /* the stand-in */
static char g_fonts[1024];                   /* the Android root's fonts */
static FT_Library g_ft;
static pthread_mutex_t g_ft_lock = PTHREAD_MUTEX_INITIALIZER;

/* ------------------------------------------------------------------------------------------------------------ faces */

typedef struct typeface {
    face *main;
    int generic, weight;
    bool italic;
    bool fake_bold, fake_italic;                 /* what the file lacks, made at drawing */
    char family[48];
} typeface;

static face *face_open(const char *path, const void *data, size_t size)
{
    face *f;
    FT_Face ft = NULL;
    if (!g_ft && FT_Init_FreeType(&g_ft) != 0) return NULL;
    if (path ? FT_New_Face(g_ft, path, 0, &ft) != 0 : FT_New_Memory_Face(g_ft, (const FT_Byte *)data, (FT_Long)size, 0, &ft) != 0 && !(ft = pictures_face(g_ft, (const uint8_t *)data, size)))
        return NULL;
    f = (face *)calloc(1, sizeof(*f));
    f->em = (int)ft->units_per_EM;
    if (!(ft->face_flags & FT_FACE_FLAG_SCALABLE) && (!data || !(f->pics = pictures_open((const uint8_t *)data, size, &f->em)))) {
        FT_Done_Face(ft);
        free(f);
        return NULL;
    }
    FT_Select_Charmap(ft, FT_ENCODING_UNICODE);
    f->ft = ft;
    f->nglyphs = (int)ft->num_glyphs;
    f->advances = (float *)malloc(sizeof(float) * (size_t)(f->nglyphs > 0 ? f->nglyphs : 1));
    {
        int i;
        for (i = 0; i < f->nglyphs; i++) f->advances[i] = NAN;
    }
    return f;
}

/*
 * The font of colour emoji: Android's in the root, else the phone's own, whose pictures are half as large and end with Unicode 6. Its file is
 * viewed: 9 MB, of which a run needs what it draws.
 */
static face *emoji_face(void)
{
    static face *f;
    static bool tried;
    char path[1200];
    int i;
    if (tried) return f;
    tried = true;
    for (i = 0; i < 2 && !f; i++) {
        struct stat st;
        void *bytes;
        int fd;
        if (i == 0) snprintf(path, sizeof(path), "%s/NotoColorEmoji.ttf", g_fonts);
        else snprintf(path, sizeof(path), "%s", "/usr/fonts/font_repository/monotype/NotoColorEmoji.ttf");
        fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        if (fstat(fd, &st) == 0 && st.st_size > 0) {
            bytes = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
            if (bytes != MAP_FAILED && !(f = face_open(NULL, bytes, (size_t)st.st_size))) munmap(bytes, (size_t)st.st_size);
        }
        close(fd);
    }
    player_log("gfx: colour emoji: %s", f ? path : "no font of them");
    return f;
}

/* A file of the root's fonts: NULL when it is not there. Each file opened once. */
static face *root_face(const char *file)
{
    static struct { char name[48]; face *f; bool tried; } opened[40];
    char path[1200];
    int i;
    for (i = 0; i < 40 && opened[i].name[0]; i++)
        if (!strcmp(opened[i].name, file)) return opened[i].f;
    if (i == 40) return NULL;
    snprintf(opened[i].name, sizeof(opened[i].name), "%s", file);
    snprintf(path, sizeof(path), "%s/%s", g_fonts, file);
    opened[i].f = face_open(path, NULL, 0);
    if (!opened[i].f) player_log("gfx: no font %s", path);
    return opened[i].f;
}

/* ------------------------------------------------------------------------------------------- the phone's own fonts */

#define FONTS "/usr/fonts/font_repository/"

/*
 * The phone's fonts as BB10's own font list names them (/etc/fontconfig/local.conf): the family's name in fonts.xml, the family's own name
 * (the alias a page asks for it by), its file under FONTS, weight and slant. Every font of the phone's repository (monotype, dejavu), but the
 * emoji's (Android's own, or the phone's where the root has none: emoji_face). Condensed faces are families of their own.
 */
typedef struct bb10_font { const char *family, *name, *file; int weight; bool italic; } bb10_font;
static const bb10_font k_bb10[] = {
    { "akhbar-mt-ots", "Akhbar MT OTS", "monotype/AkhbarOTS.ttf", 400, false },
    { "akhbar-mt-ots", "Akhbar MT OTS", "monotype/AkhbarOTS-Bold.ttf", 700, false },
    { "andale-mono", "Andale Mono", "monotype/andalemo.ttf", 400, false },
    { "arial", "Arial", "monotype/arial.ttf", 400, false },
    { "arial", "Arial", "monotype/ariali.ttf", 400, true },
    { "arial", "Arial", "monotype/arialbd.ttf", 700, false },
    { "arial", "Arial", "monotype/arialbi.ttf", 700, true },
    { "arial", "Arial", "monotype/ariblk.ttf", 900, false },
    { "arialhebrew", "ArialHebrew", "monotype/arialhebrew.ttf", 400, false },
    { "arialhebrew", "ArialHebrew", "monotype/arialhebrewi.ttf", 400, true },
    { "arialhebrew", "ArialHebrew", "monotype/arialhebrewbd.ttf", 700, false },
    { "arialhebrew", "ArialHebrew", "monotype/arialhebrewbi.ttf", 700, true },
    { "bengali-ots", "Bengali OTS", "monotype/BengaliOTS.ttf", 400, false },
    { "browallia-new", "Browallia New", "monotype/browa.ttf", 400, false },
    { "browallia-new", "Browallia New", "monotype/browai.ttf", 400, true },
    { "browallia-new", "Browallia New", "monotype/browab.ttf", 700, false },
    { "browallia-new", "Browallia New", "monotype/browaz.ttf", 700, true },
    { "comic-sans-ms", "Comic Sans MS", "monotype/comic.ttf", 400, false },
    { "comic-sans-ms", "Comic Sans MS", "monotype/comicbd.ttf", 700, false },
    { "courier-new", "Courier New", "monotype/cour.ttf", 400, false },
    { "courier-new", "Courier New", "monotype/couri.ttf", 400, true },
    { "courier-new", "Courier New", "monotype/courbd.ttf", 700, false },
    { "courier-new", "Courier New", "monotype/courbi.ttf", 700, true },
    { "dejavu-sans", "DejaVu Sans", "dejavu/DejaVuSans-ExtraLight.ttf", 200, false },
    { "dejavu-sans", "DejaVu Sans", "dejavu/DejaVuSans.ttf", 400, false },
    { "dejavu-sans", "DejaVu Sans", "dejavu/DejaVuSans-Oblique.ttf", 400, true },
    { "dejavu-sans", "DejaVu Sans", "dejavu/DejaVuSans-Bold.ttf", 700, false },
    { "dejavu-sans", "DejaVu Sans", "dejavu/DejaVuSans-BoldOblique.ttf", 700, true },
    { "dejavu-sans-condensed", "DejaVu Sans Condensed", "dejavu/DejaVuSansCondensed.ttf", 400, false },
    { "dejavu-sans-condensed", "DejaVu Sans Condensed", "dejavu/DejaVuSansCondensed-Oblique.ttf", 400, true },
    { "dejavu-sans-condensed", "DejaVu Sans Condensed", "dejavu/DejaVuSansCondensed-Bold.ttf", 700, false },
    { "dejavu-sans-condensed", "DejaVu Sans Condensed", "dejavu/DejaVuSansCondensed-BoldOblique.ttf", 700, true },
    { "dejavu-sans-mono", "DejaVu Sans Mono", "dejavu/DejaVuSansMono.ttf", 400, false },
    { "dejavu-sans-mono", "DejaVu Sans Mono", "dejavu/DejaVuSansMono-Oblique.ttf", 400, true },
    { "dejavu-sans-mono", "DejaVu Sans Mono", "dejavu/DejaVuSansMono-Bold.ttf", 700, false },
    { "dejavu-sans-mono", "DejaVu Sans Mono", "dejavu/DejaVuSansMono-BoldOblique.ttf", 700, true },
    { "dejavu-serif", "DejaVu Serif", "dejavu/DejaVuSerif.ttf", 400, false },
    { "dejavu-serif", "DejaVu Serif", "dejavu/DejaVuSerif-Italic.ttf", 400, true },
    { "dejavu-serif", "DejaVu Serif", "dejavu/DejaVuSerif-Bold.ttf", 700, false },
    { "dejavu-serif", "DejaVu Serif", "dejavu/DejaVuSerif-BoldItalic.ttf", 700, true },
    { "dejavu-serif-condensed", "DejaVu Serif Condensed", "dejavu/DejaVuSerifCondensed.ttf", 400, false },
    { "dejavu-serif-condensed", "DejaVu Serif Condensed", "dejavu/DejaVuSerifCondensed-Italic.ttf", 400, true },
    { "dejavu-serif-condensed", "DejaVu Serif Condensed", "dejavu/DejaVuSerifCondensed-Bold.ttf", 700, false },
    { "dejavu-serif-condensed", "DejaVu Serif Condensed", "dejavu/DejaVuSerifCondensed-BoldItalic.ttf", 700, true },
    { "devanagari-ots", "Devanagari OTS", "monotype/DevanagariOTS.ttf", 400, false },
    { "georgia", "Georgia", "monotype/georgia.ttf", 400, false },
    { "georgia", "Georgia", "monotype/georgiai.ttf", 400, true },
    { "georgia", "Georgia", "monotype/georgiab.ttf", 700, false },
    { "georgia", "Georgia", "monotype/georgiaz.ttf", 700, true },
    { "gujarati-ots", "Gujarati OTS", "monotype/GujaratiOTS.ttf", 400, false },
    { "gurmukhi-ots", "Gurmukhi OTS", "monotype/Gurmukhi.ttf", 400, false },
    { "heiseikakugoth-jis0213c", "HeiseiKakuGoth_JIS0213C", "monotype/HeiseiKakuGothW5_213_C.ttf", 400, false },
    { "heiseikakugoth-jis0213c", "HeiseiKakuGoth_JIS0213C", "monotype/HeiseiKakuGoth_JIS0213-B_C.ttf", 700, false },
    { "heiseimincho-jis0213", "HeiseiMincho_JIS0213", "monotype/HeiseiMinchoW3_JIS0213_C.ttf", 400, false },
    { "impact", "Impact", "monotype/impact.ttf", 400, false },
    { "kannada-ots", "Kannada OTS", "monotype/KannadaOTS.ttf", 400, false },
    { "malayalam-ots", "Malayalam OTS", "monotype/MalayalamOTS.ttf", 400, false },
    { "malgun-gothic", "Malgun Gothic", "monotype/malgun.ttf", 400, false },
    { "malgun-gothic", "Malgun Gothic", "monotype/malgunbd.ttf", 700, false },
    { "mangal", "Mangal", "monotype/mangal.ttf", 400, false },
    { "mangal", "Mangal", "monotype/mangalb.ttf", 700, false },
    { "mhei-hk", "MHei HK", "monotype/MHeiHK.ttf", 500, false },
    { "mhei-hk", "MHei HK", "monotype/MHeiHKBd.ttf", 700, false },
    { "monotype-hei-gb18030", "Monotype Hei GB18030", "monotype/MHeiM.GB18030_200910.ttf", 500, false },
    { "monotype-hei-gb18030", "Monotype Hei GB18030", "monotype/MHeiB.GB18030_200910.ttf", 700, false },
    { "msung-cp950", "MSung CP950", "monotype/MSungM.cp950.v311.1.ttf", 500, false },
    { "mt-extra", "MT Extra", "monotype/MTEXTRA.TTF", 400, false },
    { "pictographs-mt", "Pictographs MT", "monotype/PictographsMT.ttf", 400, false },
    { "sinhala-ots", "Sinhala OTS", "monotype/SinhalaOTS.TTF", 400, false },
    { "slate-pro", "Slate Pro", "monotype/SlatePro-Light.ttf", 300, false },
    { "slate-pro", "Slate Pro", "monotype/SlatePro-LightItalic.ttf", 300, true },
    { "slate-pro", "Slate Pro", "monotype/SlatePro.ttf", 400, false },
    { "slate-pro", "Slate Pro", "monotype/SlatePro-Italic.ttf", 400, true },
    { "slate-pro", "Slate Pro", "monotype/SlatePro-Medium.ttf", 500, false },
    { "slate-pro", "Slate Pro", "monotype/SlatePro-MediumItalic.ttf", 500, true },
    { "slate-pro", "Slate Pro", "monotype/SlatePro-Bold.ttf", 700, false },
    { "slate-pro", "Slate Pro", "monotype/SlatePro-BoldItalic.ttf", 700, true },
    { "slate-pro-condensed", "Slate Pro Condensed", "monotype/SlatePro-Condensed.ttf", 400, false },
    { "slate-pro-condensed", "Slate Pro Condensed", "monotype/SlatePro-MediumCondensed.ttf", 500, false },
    { "slate-pro-condensed", "Slate Pro Condensed", "monotype/SlatePro-BoldCondensed.ttf", 700, false },
    { "symbol", "Symbol", "monotype/symbol.ttf", 400, false },
    { "tahoma", "Tahoma", "monotype/tahoma.ttf", 400, false },
    { "tahoma", "Tahoma", "monotype/tahomabd.ttf", 700, false },
    { "tahomathai", "TahomaThai", "monotype/TahomaThai.ttf", 400, false },
    { "tahomathai", "TahomaThai", "monotype/TahomaThaiBold.ttf", 700, false },
    { "tamil-ots", "Tamil OTS", "monotype/TamilOTS.ttf", 400, false },
    { "telugu-ots", "Telugu OTS", "monotype/TeluguOTS.ttf", 400, false },
    { "times-new-roman", "Times New Roman", "monotype/times.ttf", 400, false },
    { "times-new-roman", "Times New Roman", "monotype/timesi.ttf", 400, true },
    { "times-new-roman", "Times New Roman", "monotype/timesbd.ttf", 700, false },
    { "times-new-roman", "Times New Roman", "monotype/timesbi.ttf", 700, true },
    { "trebuchet-ms", "Trebuchet MS", "monotype/trebuc.ttf", 400, false },
    { "trebuchet-ms", "Trebuchet MS", "monotype/trebucit.ttf", 400, true },
    { "trebuchet-ms", "Trebuchet MS", "monotype/trebucbd.ttf", 700, false },
    { "trebuchet-ms", "Trebuchet MS", "monotype/trebucbi.ttf", 700, true },
    { "univers-next-arabic", "Univers Next Arabic", "monotype/UniversNextArabic-Light.ttf", 300, false },
    { "univers-next-arabic", "Univers Next Arabic", "monotype/UniversNextArabic-Regular.ttf", 400, false },
    { "univers-next-arabic", "Univers Next Arabic", "monotype/UniversNextArabic-Bold.ttf", 700, false },
    { "verdana", "Verdana", "monotype/verdana.ttf", 400, false },
    { "verdana", "Verdana", "monotype/verdanai.ttf", 400, true },
    { "verdana", "Verdana", "monotype/verdanab.ttf", 700, false },
    { "verdana", "Verdana", "monotype/verdanaz.ttf", 700, true },
    { "webdings", "Webdings", "monotype/webdings.ttf", 400, false },
    { "wingdings", "Wingdings", "monotype/wingding.ttf", 400, false },
    { "wingdings-2", "Wingdings 2", "monotype/WINGDNG2.ttf", 400, false },
    { "wingdings-3", "Wingdings 3", "monotype/WINGDNG3.ttf", 400, false },
};
enum { BB10 = (int)(sizeof(k_bb10) / sizeof(k_bb10[0])) };

/* A file of the phone's fonts: NULL when it is not there. Each file opened once. */
static face *phone_face(const char *file)
{
    static struct { char name[48]; face *f; bool tried; } opened[128];
    char path[256];
    int i;
    for (i = 0; i < 128 && opened[i].name[0]; i++)
        if (!strcmp(opened[i].name, file)) return opened[i].f;
    if (i == 128) return NULL;
    snprintf(opened[i].name, sizeof(opened[i].name), "%s", file);
    snprintf(path, sizeof(path), FONTS "%s", file);
    opened[i].f = face_open(path, NULL, 0);
    if (!opened[i].f) player_log("gfx: no font %s", path);
    return opened[i].f;
}

/* A family name made a slug: lower case, letters and digits kept, a run of anything else one '-'. */
static void family_slug(const char *name, char *out, size_t cap)
{
    size_t n = 0;
    bool dash = false;
    for (; name && *name && n + 1 < cap; name++) {
        char c = *name;
        if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            out[n++] = c;
            dash = false;
        } else if (n && !dash) {
            out[n++] = '-';
            dash = true;
        }
    }
    while (n && out[n - 1] == '-') n--;
    out[n] = 0;
}

/* The generic names and aliases BB10's fontconfig gives (local.conf: sans-serif Slate Pro, serif Georgia, monospace DejaVu Sans Mono,
 * fantasy Impact, cursive Comic Sans MS), and Android's generic families the same way; the root's own families keep their names. */
static const char *family_bb10(const char *slug)
{
    static const struct { const char *from, *to; } aliases[] = {
        { "sans-serif", "slate-pro" }, { "sans-serif-thin", "slate-pro" }, { "sans-serif-light", "slate-pro" }, { "sans-serif-medium", "slate-pro" },
        { "sans-serif-black", "slate-pro" }, { "sans-serif-condensed", "slate-pro-condensed" }, { "sans-serif-condensed-light", "slate-pro-condensed" },
        { "sans-serif-condensed-medium", "slate-pro-condensed" }, { "serif", "georgia" }, { "monospace", "dejavu-sans-mono" },
        { "serif-monospace", "dejavu-sans-mono" }, { "sans-serif-monospace", "dejavu-sans-mono" }, { "fantasy", "impact" }, { "cursive", "comic-sans-ms" },
        { "slate", "slate-pro" }, { "times", "times-new-roman" }, { "courier", "courier-new" },
    };
    int i;
    for (i = 0; i < (int)(sizeof(aliases) / sizeof(aliases[0])); i++)
        if (!strcmp(slug, aliases[i].from)) return aliases[i].to;
    return slug;
}

/* The face of a family of BB10's at the nearest weight and slant; fake_bold/fake_italic what its files lack. NULL when no such family. */
static face *bb10_face(const char *slug, int weight, bool italic, bool *fake_bold, bool *fake_italic)
{
    int i, best = -1, best_w = 0;
    bool any_italic = false;
    for (i = 0; i < BB10; i++)
        if (!strcmp(k_bb10[i].family, slug) && k_bb10[i].italic) any_italic = true;
    for (i = 0; i < BB10; i++) {
        if (strcmp(k_bb10[i].family, slug)) continue;
        if (any_italic && k_bb10[i].italic != italic) continue;
        if (best < 0 || abs(k_bb10[i].weight - weight) < abs(best_w - weight)) {
            best = i;
            best_w = k_bb10[i].weight;
        }
    }
    if (best < 0) return NULL;
    *fake_bold = weight >= 600 && k_bb10[best].weight < 600;
    *fake_italic = italic && !k_bb10[best].italic;
    return phone_face(k_bb10[best].file);
}

/* A family's typeface: BB10's own fonts by name (its fontconfig's choices for the generic families; Slate Pro when none is asked for),
 * Android's own by name (roboto, roboto-condensed, noto-serif, droid-sans-mono), at the nearest weight and slant its files have. */
static typeface *typeface_make(const char *family, int generic, int weight, bool italic)
{
    static const struct { int weight; const char *name; } roboto[] = {
        { 100, "Thin" }, { 300, "Light" }, { 400, "Regular" }, { 500, "Medium" }, { 700, "Bold" }, { 900, "Black" },
    };
    typeface *t = (typeface *)calloc(1, sizeof(*t));
    char file[64], slug[48];
    const char *res;
    bool fake_bold = false, fake_italic = false;
    int i;
    t->generic = generic;
    t->weight = weight;
    t->italic = italic;
    family_slug(family && family[0] ? family : "sans-serif", slug, sizeof(slug));
    if (!slug[0]) snprintf(slug, sizeof(slug), "sans-serif");
    res = family_bb10(slug);
    snprintf(t->family, sizeof(t->family), "%s", res);
    t->main = bb10_face(res, weight, italic, &fake_bold, &fake_italic);
    if (!t->main) {
        if (!strcmp(res, "roboto")) {
            int best = 2;
            for (i = 0; i < 6; i++)
                if (abs(roboto[i].weight - weight) < abs(roboto[best].weight - weight)) best = i;
            if (italic) snprintf(file, sizeof(file), "Roboto-%sItalic.ttf", best == 2 ? "" : roboto[best].name);
            else snprintf(file, sizeof(file), "Roboto-%s.ttf", roboto[best].name);
            t->main = root_face(file);
            if (t->main) {
                fake_bold = weight >= 600 && roboto[best].weight < 600;
                fake_italic = italic && !strstr(file, "Italic");
            }
        } else if (!strcmp(res, "roboto-condensed")) {
            /* (Roboto Condensed has Light, Regular, Medium and Bold.) */
            const char *w = weight >= 650 ? "Bold" : weight >= 450 ? "Medium" : weight <= 350 ? "Light" : "Regular";
            if (italic) snprintf(file, sizeof(file), "RobotoCondensed-%sItalic.ttf", !strcmp(w, "Regular") ? "" : w);
            else snprintf(file, sizeof(file), "RobotoCondensed-%s.ttf", w);
            t->main = root_face(file);
            if (t->main) fake_italic = italic && !strstr(file, "Italic");
        } else if (!strcmp(res, "noto-serif")) {
            snprintf(file, sizeof(file), "NotoSerif-%s.ttf", weight >= 600 ? (italic ? "BoldItalic" : "Bold") : (italic ? "Italic" : "Regular"));
            t->main = root_face(file);
        } else if (!strcmp(res, "droid-sans-mono")) {
            t->main = root_face("DroidSansMono.ttf");
            if (t->main) {
                fake_bold = weight >= 600;
                fake_italic = italic;
            }
        } else if (!strcmp(res, "sans-serif-smallcaps")) {
            t->main = root_face("CarroisGothicSC-Regular.ttf");
            if (t->main) {
                fake_bold = weight >= 600;
                fake_italic = italic;
            }
        } else if (!strcmp(res, "casual")) {
            t->main = root_face("ComingSoon.ttf");
            if (t->main) {
                fake_bold = weight >= 600;
                fake_italic = italic;
            }
        }
    }
    if (!t->main) {
        t->main = root_face("Roboto-Regular.ttf");
        fake_bold = weight >= 600;
        fake_italic = italic;
        snprintf(t->family, sizeof(t->family), "%s", "roboto");
    }
    t->fake_bold = fake_bold;
    t->fake_italic = fake_italic;
    return t;
}

/*
 * The phone's fonts by the writing they are for, in the order they are asked for a character Android's face lacks: each file once, opened as
 * it is first needed, and only for the characters it is here for, but for DejaVu Sans, the widest, which is asked for anything. (All sixty
 * of the phone's were asked one after another: the first Bengali word took 1.4 s, and the last ones never had their turn.)
 * `langs`: as Android's fonts.xml says it, for what draws its own text by that list -- a WebView's Chromium, Flutter
 * (megler_run_config.host_fonts): the order there is this one too.
 */
typedef struct own_font { const char *langs, *file; uint32_t from[4], to[4]; } own_font;
static const own_font k_own[] = {
    { "und-Arab", "monotype/UniversNextArabic-Regular.ttf", { 0x0600, 0x0750, 0xFB50, 0xFE70 }, { 0x06FF, 0x08FF, 0xFDFF, 0xFEFC } },
    { "und-Hebr", "monotype/arialhebrew.ttf", { 0x0590, 0xFB1D }, { 0x05FF, 0xFB4F } },
    { "und-Thai", "monotype/TahomaThai.ttf", { 0x0E00 }, { 0x0E7F } },
    { "und-Deva", "monotype/DevanagariOTS.ttf", { 0x0900 }, { 0x097F } },
    { "und-Beng", "monotype/BengaliOTS.ttf", { 0x0980 }, { 0x09FF } },
    { "und-Guru", "monotype/Gurmukhi.ttf", { 0x0A00 }, { 0x0A7F } },
    { "und-Gujr", "monotype/GujaratiOTS.ttf", { 0x0A80 }, { 0x0AFF } },
    { "und-Taml", "monotype/TamilOTS.ttf", { 0x0B80 }, { 0x0BFF } },
    { "und-Telu", "monotype/TeluguOTS.ttf", { 0x0C00 }, { 0x0C7F } },
    { "und-Knda", "monotype/KannadaOTS.ttf", { 0x0C80 }, { 0x0CFF } },
    { "und-Mlym", "monotype/MalayalamOTS.ttf", { 0x0D00 }, { 0x0D7F } },
    { "und-Sinh", "monotype/SinhalaOTS.TTF", { 0x0D80 }, { 0x0DFF } },
    { "und-Armn und-Geor und-Laoo und-Cans und-Zsym", "dejavu/DejaVuSans.ttf", { 0 }, { 0x10FFFF } },
    { "zh-Hans", "monotype/MHeiM.GB18030_200910.ttf", { 0x2E80, 0x3105, 0xF900, 0x20000 }, { 0x303F, 0x312F, 0xFFEF, 0x2FFFF } },
    { "zh-Hans", "monotype/MHeiM.GB18030_200910.ttf", { 0x31A0, 0x3200 }, { 0x31EF, 0x9FFF } },
    { "zh-Hant zh-Bopo", "monotype/MHeiHK.ttf", { 0x2E80, 0xF900, 0x20000 }, { 0x9FFF, 0xFFEF, 0x2FFFF } },
    { "ja", "monotype/HeiseiKakuGothW5_213_C.ttf", { 0x2E80, 0xF900, 0x20000 }, { 0x9FFF, 0xFFEF, 0x2FFFF } },
    { "ko", "monotype/malgun.ttf", { 0x1100, 0x3130, 0xAC00, 0x3200 }, { 0x11FF, 0x318F, 0xD7AF, 0x32FF } },
    { NULL, "monotype/PictographsMT.ttf", { 0x2000, 0x1F000 }, { 0x2BFF, 0x1FAFF } },
    { NULL, "monotype/arial.ttf", { 0 }, { 0x10FFFF } },
};
enum { OWN = (int)(sizeof(k_own) / sizeof(k_own[0])) };

/* The face for a character the main face lacks, and its glyph; NULL when no font has it. Under g_ft_lock. */
static face *fallback_for(uint32_t cp, FT_UInt *glyph)
{
    static face *opened[OWN];
    static bool tried[OWN];
    int i, k;
    for (i = 0; i < OWN; i++) {
        const own_font *o = &k_own[i];
        for (k = 0; k < 4 && !(cp >= o->from[k] && cp <= o->to[k]); k++) { }
        if (k == 4) continue;
        if (!tried[i]) {
            char path[256];
            tried[i] = true;
            if (i > 0 && !strcmp(o->file, k_own[i - 1].file)) {
                if (!tried[i - 1]) tried[i - 1] = true, snprintf(path, sizeof(path), FONTS "%s", o->file), opened[i - 1] = face_open(path, NULL, 0);
                opened[i] = opened[i - 1];
            } else {
                snprintf(path, sizeof(path), FONTS "%s", o->file);
                opened[i] = face_open(path, NULL, 0);
            }
        }
        if (opened[i] && (*glyph = FT_Get_Char_Index(opened[i]->ft, cp)) != 0) return opened[i];
    }
    return NULL;
}

/*
 * The phone's fonts for Android's list of them: each named family of BB10's (k_bb10), each fallback font of k_own's, and the phone's
 * emoji where the root has none of Android's. Those that are there. How many. (Asked of each file, not read: a font is opened only when
 * an app draws with it.)
 */
int player_gfx_host_fonts(megler_host_font *out, int cap)
{
    static char paths[OWN + BB10 + 2][96], emoji[1200];
    int i, n = 0;
    snprintf(emoji, sizeof(emoji), "%s/NotoColorEmoji.ttf", g_fonts);
    if (access(emoji, R_OK) != 0 && n < cap) {
        snprintf(emoji, sizeof(emoji), "%s", FONTS "monotype/NotoColorEmoji.ttf");
        if (access(emoji, R_OK) == 0) {
            out[n].path = emoji;
            out[n].index = 0;
            out[n].langs = "und-Zsye";
            out[n].family = NULL;
            out[n].name = NULL;
            out[n].weight = 0;
            out[n].italic = 0;
            n++;
        }
    }
    for (i = 0; i < OWN && n < cap; i++) {
        if (!k_own[i].langs || (i > 0 && !strcmp(k_own[i].file, k_own[i - 1].file))) continue;
        snprintf(paths[n], sizeof(paths[n]), FONTS "%s", k_own[i].file);
        if (access(paths[n], R_OK) != 0) continue;
        out[n].path = paths[n];
        out[n].index = 0;
        out[n].langs = k_own[i].langs;
        out[n].family = NULL;
        out[n].name = NULL;
        out[n].weight = 0;
        out[n].italic = 0;
        n++;
    }
    for (i = 0; i < BB10 && n < cap; i++) {
        snprintf(paths[n], sizeof(paths[n]), FONTS "%s", k_bb10[i].file);
        if (access(paths[n], R_OK) != 0) continue;
        out[n].path = paths[n];
        out[n].index = 0;
        out[n].langs = NULL;
        out[n].family = k_bb10[i].family;
        out[n].name = k_bb10[i].name;
        out[n].weight = k_bb10[i].weight;
        out[n].italic = k_bb10[i].italic ? 1 : 0;
        n++;
    }
    return n;
}

/* ------------------------------------------------------------------------------------------------------ text runs */

/* One cluster of a run: the code point, the face and glyph that draw it, where it starts in the text and its advance. */
typedef struct glyph_at {
    face *f;
    FT_UInt glyph;
    int unit;                                    /* index of its first code unit */
    int units;                                   /* how many code units it is */
    float advance;                               /* in the drawing's coordinates, spacing included */
    float x, y;                                  /* its pen position from the run's start; how far it is moved down */
    bool ink;
} glyph_at;

static float glyph_advance(face *f, FT_UInt g)
{
    if (g >= (FT_UInt)f->nglyphs) return 0;
    if (f->pics) return pictures_advance(f->pics, g);
    if (isnan(f->advances[g])) {
        f->advances[g] = FT_Load_Glyph(f->ft, g, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP | FT_LOAD_IGNORE_TRANSFORM) == 0
                             ? (float)f->ft->glyph->advance.x
                             : 0.0f;
    }
    return f->advances[g];
}

float text_advance(face *f, FT_UInt g) { return glyph_advance(f, g); }

static bool ignorable(uint32_t c)
{
    /* (A soft hyphen too: where a line ends at one the framework draws a hyphen after it. And U+FEFF, with which Android fills the place of what an ellipsis stands for.) */
    return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0xAD || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2060 && c <= 0x2064) ||
           (c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || (c >= 0xE0100 && c <= 0xE01EF);
}

/* A combining mark: it joins the cluster before it (advancing nothing of its own). */
static bool combining(uint32_t c)
{
    return (c >= 0x0300 && c <= 0x036F) || (c >= 0x1AB0 && c <= 0x1AFF) || (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x20D0 && c <= 0x20FF) ||
           (c >= 0xFE20 && c <= 0xFE2F);
}

/*
 * A character that may need more than a glyph of its own: writing that joins, reorders, stacks or runs right to left; what makes
 * emoji of several characters; and the signs that are emoji where Android's own face lacks them.
 */
static bool needs_shaping(uint32_t c)
{
    if (c < 0x0590) return false;
    if (c < 0x10A0 || (c >= 0x1780 && c <= 0x18AF) || (c >= 0x1A20 && c <= 0x1AAF)) return true;
    if (c < 0x200D) return false;
    if (c == 0x200D || c == 0x200F || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) || c == 0x20E3) return true;
    if (c < 0x2300) return false;
    return c <= 0x23FF || (c >= 0x25A0 && c <= 0x27BF) || (c >= 0x2B00 && c <= 0x2BFF) || (c >= 0xFB1D && c <= 0xFDFF) || (c >= 0xFE00 && c <= 0xFE0F) ||
           (c >= 0xFE70 && c <= 0xFEFC) || (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0xE0020 && c <= 0xE007F) || (c >= 0x10800 && c <= 0x10FFF) ||
           (c >= 0x1E800 && c <= 0x1EFFF);
}

static uint32_t code_at(const uint16_t *text, int count, int i, int *units)
{
    const uint32_t c = text[i];
    *units = 1;
    if (c < 0xD800 || c > 0xDBFF || i + 1 >= count || text[i + 1] < 0xDC00 || text[i + 1] > 0xDFFF) return c;
    *units = 2;
    return 0x10000 + ((c - 0xD800) << 10) + (text[i + 1] - 0xDC00);
}

/* The writing a character is of, for a run of HarfBuzz's to be of one: 0 what goes with any, 1 the kinds that need no shaping. */
static int writing_of(uint32_t c)
{
    if (c < 0x0590) return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x00C0 ? 1 : 0;
    if (c <= 0x05FF || (c >= 0xFB1D && c <= 0xFB4F)) return 2;
    if ((c >= 0x0660 && c <= 0x0669) || c == 0x060C || c == 0x061B || c == 0x061F || c == 0x0640) return 3;
    if (c <= 0x06FF || (c >= 0x0750 && c <= 0x077F) || (c >= 0x08A0 && c <= 0x08FF) || (c >= 0xFB50 && c <= 0xFDFF) || (c >= 0xFE70 && c <= 0xFEFC)) return 3;
    if (c < 0x10A0) return c == 0x0964 || c == 0x0965 ? 0 : 0x100 + (int)(c >> 7);
    if (c >= 0x1780 && c <= 0x17FF) return 4;
    if (c >= 0x1800 && c <= 0x18AF) return 5;
    if (c >= 0x2000 && c <= 0x2BFF) return 0;
    if (c >= 0xFE00 && c <= 0xFE0F) return 0;
    if (c >= 0x1F000) return 0;
    return 1;
}

/* A run laid out by shaping, as kept: in ems, whatever the size and the spacing it is drawn with. */
typedef struct kept_run {
    face *mainf;
    uint16_t *text;
    int count, n;
    bool leftward;                               /* of a line that goes from right to left */
    glyph_at *glyphs;                            /* advance, x (what it is moved by) and y in ems */
} kept_run;
#define RUNS 256
static kept_run g_runs[RUNS];

typedef struct letter { uint32_t c; int unit; face *f; FT_UInt glyph; int writing; } letter;

/* The face each character is drawn with, as Android takes it: an emoji's from the font of them, a mark's and a space's its letter's. */
static void faces_of(letter *l, int n, face *mainf)
{
    face *emoji = emoji_face(), *prev = NULL;
    int i;
    for (i = 0; i < n; i++) {
        const uint32_t c = l[i].c, next = i + 1 < n ? l[i + 1].c : 0, after = i + 2 < n ? l[i + 2].c : 0;
        FT_UInt g = 0;
        face *f = NULL;
        if (prev && (c == 0x200C || c == 0x200D || combining(c) || c == 0x20E3 || (c >= 0xFE00 && c <= 0xFE0F) || (c >= 0xE0100 && c <= 0xE01EF) ||
                     (prev == emoji && ((c >= 0x1F3FB && c <= 0x1F3FF) || (c >= 0xE0020 && c <= 0xE007F))))) {
            f = prev;
            g = FT_Get_Char_Index(f->ft, c);
        } else if (emoji && (next == 0xFE0F || next == 0x20E3 || (i > 0 && l[i - 1].c == 0x200D && prev == emoji)) &&
                   (next != 0xFE0F || c > 0x39 || after == 0x20E3) && (g = FT_Get_Char_Index(emoji->ft, c)) != 0) {
            f = emoji;
        } else if (prev && prev != emoji && (c == ' ' || c == 0xA0 || c == '!' || c == ',' || c == '-' || c == '.' || c == ':' || c == ';' || c == '?') &&
                   (g = FT_Get_Char_Index(prev->ft, c)) != 0) {
            f = prev;
        } else if ((g = FT_Get_Char_Index(mainf->ft, c)) != 0 || c == ' ' || ignorable(c)) {
            f = mainf;
        } else if (emoji && next != 0xFE0E && (g = FT_Get_Char_Index(emoji->ft, c)) != 0) {
            f = emoji;
        } else if (!(f = fallback_for(c, &g))) {
            f = mainf;
        }
        l[i].f = prev = f;
        l[i].glyph = g;
    }
}

/* A part of one face, writing and direction: letters [a, b); its glyphs added to `out` from left to right. */
static int part_glyphs(const uint16_t *text, int count, const letter *l, int a, int b, int end, bool rtl, glyph_at *out, int cap)
{
    face *f = l[a].f;
    shaped few[64], *s = few;
    int room = 3 * (end - l[a].unit) + 8, n, i, k;
    if (room > 64 && !(s = (shaped *)malloc(sizeof(shaped) * (size_t)room))) return 0;
    if (room < 64) room = 64;
    n = shape_run(f, text, count, l[a].unit, end - l[a].unit, rtl, s, room);
    if (n < 0) {
        /* (No HarfBuzz: a glyph a character, in the order they stand.) */
        for (n = 0, i = a; i < b; i++) {
            const letter *e = &l[rtl ? b - 1 - (i - a) : i];
            if (combining(e->c) || ignorable(e->c)) continue;
            s[n].glyph = e->glyph;
            s[n].unit = e->unit;
            s[n].advance = glyph_advance(f, e->glyph);
            s[n].dx = s[n].dy = 0;
            n++;
        }
    }
    for (i = 0; i < n && i < cap; i++) {
        glyph_at *g = &out[i];
        int lo = a, hi = b - 1;
        memset(g, 0, sizeof(*g));
        while (lo < hi) {
            k = (lo + hi + 1) / 2;
            if (l[k].unit <= s[i].unit) lo = k; else hi = k - 1;
        }
        g->f = f;
        g->glyph = s[i].glyph;
        g->unit = s[i].unit;
        /* (A control character or a direction mark takes no room, whatever the font has for it.) */
        if (!ignorable(l[lo].c) || l[lo].c == 0x200D) {
            g->advance = s[i].advance / (float)f->em;
            g->ink = l[lo].c != ' ' && l[lo].c != 0xA0;
        }
        g->x = s[i].dx / (float)f->em;
        g->y = -s[i].dy / (float)f->em;
    }
    n = i;
    if (s != few) free(s);
    return n;
}

static kept_run *run_shaped(const uint16_t *given, int count, bool leftward, face *mainf)
{
    unsigned h = (unsigned)(uintptr_t)mainf * 2654435761u + leftward;
    kept_run *k;
    letter *l;
    direction_run *dirs;
    uint16_t *text;
    unsigned char *starts;
    int i, n = 0, nd, d, cap = 3 * count + 16, units;
    for (i = 0; i < count; i++) h = (h ^ given[i]) * 16777619u;
    k = &g_runs[(h ^ (h >> 16)) & (RUNS - 1)];
    if (k->glyphs && k->mainf == mainf && k->count == count && k->leftward == leftward && memcmp(k->text, given, sizeof(uint16_t) * (size_t)count) == 0) return k;
    text = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)count);
    l = (letter *)malloc(sizeof(letter) * (size_t)count);
    dirs = (direction_run *)malloc(sizeof(direction_run) * (size_t)count);
    starts = (unsigned char *)calloc((size_t)count + 1, 1);
    free(k->text);
    free(k->glyphs);
    k->text = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)count);
    k->glyphs = (glyph_at *)malloc(sizeof(glyph_at) * (size_t)cap);
    k->mainf = mainf;
    k->count = count;
    k->leftward = leftward;
    k->n = 0;
    if (text && l && dirs && starts && k->text && k->glyphs) {
        memcpy(k->text, given, sizeof(uint16_t) * (size_t)count);
        memcpy(text, given, sizeof(uint16_t) * (size_t)count);
        for (i = 0; i < count; i += units) {
            l[n].c = code_at(text, count, i, &units);
            l[n].unit = i;
            l[n].writing = writing_of(l[n].c);
            if (l[n].c == '\t') l[n].c = text[i] = ' ';
            n++;
        }
        faces_of(l, n, mainf);
        /* What goes with any writing goes with the one before it, or after it at the beginning. */
        for (i = 1; i < n; i++) if (!l[i].writing) l[i].writing = l[i - 1].writing;
        for (i = n - 2; i >= 0; i--) if (!l[i].writing) l[i].writing = l[i + 1].writing;
        nd = shape_directions(text, count, leftward, dirs, count);
        for (d = 0; d < nd; d++) {
            const int from = dirs[d].start, to = dirs[d].start + dirs[d].len;
            int a = 0, b, e;
            while (a < n && l[a].unit < from) a++;
            for (e = a; e < n && l[e].unit < to; e++) { }
            /* Its parts of one face and one writing, from the left: the last first where it runs right to left. */
            if (dirs[d].rtl) {
                for (b = e; b > a; b = i) {
                    for (i = b - 1; i > a && l[i - 1].f == l[b - 1].f && l[i - 1].writing == l[b - 1].writing; i--) { }
                    k->n += part_glyphs(text, count, l, i, b, b < n ? l[b].unit : count, true, k->glyphs + k->n, cap - k->n);
                }
            } else {
                for (; a < e; a = b) {
                    for (b = a + 1; b < e && l[b].f == l[a].f && l[b].writing == l[a].writing; b++) { }
                    k->n += part_glyphs(text, count, l, a, b, b < n ? l[b].unit : count, false, k->glyphs + k->n, cap - k->n);
                }
            }
        }
        /* How far each cluster reaches: to the next that begins. */
        starts[count] = 1;
        for (i = 0; i < k->n; i++) starts[k->glyphs[i].unit] = 1;
        for (i = 0; i < k->n; i++) {
            int u = k->glyphs[i].unit + 1;
            while (!starts[u]) u++;
            k->glyphs[i].units = u - k->glyphs[i].unit;
        }
    }
    free(text);
    free(l);
    free(dirs);
    free(starts);
    return k->glyphs && k->text ? k : NULL;
}

static int lay_out_shaped(const uint16_t *text, int count, const megler_gfx_paint *paint, face *mainf, glyph_at *out, int cap, float *width)
{
    const float size = paint->text_size, sx = paint->text_scale_x > 0 ? paint->text_scale_x : 1.0f, spacing = paint->letter_spacing * size * sx;
    const kept_run *k = run_shaped(text, count, (paint->flags & MEGLER_GFX_TEXT_RTL) != 0, mainf);
    float pen = 0;
    int i;
    *width = 0;
    if (!k) return 0;
    for (i = 0; i < k->n && i < cap; i++) {
        glyph_at *g = &out[i];
        *g = k->glyphs[i];
        g->x = pen + spacing / 2 + g->x * size * sx;
        g->y *= size;
        g->advance *= size * sx;
        /* (Half of the spacing before each cluster and half behind it, in its last glyph's advance.) */
        if (i + 1 == k->n || k->glyphs[i + 1].unit != g->unit) g->advance += spacing;
        pen += g->advance;
    }
    *width = pen;
    return i;
}

/* How many glyphs a run may have. (One of a line that goes from right to left is always shaped: its marks and brackets have their places to be found.) */
static int glyphs_room(const uint16_t *text, int count, const megler_gfx_paint *paint)
{
    int i, units;
    if (count > 0 && (paint->flags & MEGLER_GFX_TEXT_RTL)) return 3 * count + 16;
    for (i = 0; i < count; i++)
        if (text[i] >= 0x0590 && needs_shaping(code_at(text, count, i, &units))) return 3 * count + 16;
    return count;
}

/*
 * The run's glyphs, laid out: `out` has room for `cap` (glyphs_room), the number used is returned, *width is the advance of it all.
 * Under g_ft_lock.
 */
static int lay_out(const uint16_t *text, int count, const megler_gfx_paint *paint, typeface *t, glyph_at *out, int cap, float *width)
{
    face *mainf = t && t->main ? t->main : NULL;
    float size = paint->text_size, sx = paint->text_scale_x > 0 ? paint->text_scale_x : 1.0f, spacing = paint->letter_spacing * size * sx, pen = 0;
    int i = 0, n = 0;
    if (!mainf) {
        *width = 0;
        return 0;
    }
    if (cap > count) return lay_out_shaped(text, count, paint, mainf, out, cap, width);
    while (i < count) {
        int units;
        uint32_t c = code_at(text, count, i, &units);
        glyph_at *g;
        if (combining(c) && n > 0) {
            out[n - 1].units += units;
            i += units;
            continue;
        }
        g = &out[n++];
        memset(g, 0, sizeof(*g));
        g->unit = i;
        g->units = units;
        g->x = pen;
        if (c == '\t') c = ' ';
        if (ignorable(c)) {
            i += units;
            continue;
        }
        g->f = mainf;
        g->glyph = FT_Get_Char_Index(mainf->ft, c);
        if (!g->glyph && c != ' ') {
            FT_UInt fg = 0;
            face *ff = fallback_for(c, &fg);
            if (ff) {
                g->f = ff;
                g->glyph = fg;
            }
        }
        g->advance = glyph_advance(g->f, g->glyph) * size / (float)g->f->em * sx + spacing;
        g->x = pen + spacing / 2;
        g->ink = text[i] != '\t' && c != ' ';
        pen += g->advance;
        i += units;
    }
    *width = pen;
    return n;
}

/* A run's clusters into a buffer of the caller's or a malloc'd one. */
#define LAY_OUT_BEGIN(text, count, paint, t)                                                                                   \
    const int room = glyphs_room(text, count, paint);                                                                                  \
    glyph_at stack_glyphs[64], *glyphs = room <= 64 ? stack_glyphs : (glyph_at *)malloc(sizeof(glyph_at) * (size_t)room);       \
    float width = 0;                                                                                                            \
    int n;                                                                                                                      \
    pthread_mutex_lock(&g_ft_lock);                                                                                             \
    n = glyphs ? lay_out(text, count, paint, (typeface *)(t) ? (typeface *)(t) : default_typeface(), glyphs, room, &width) : 0
#define LAY_OUT_END()                  \
    pthread_mutex_unlock(&g_ft_lock); \
    if (glyphs != stack_glyphs) free(glyphs)

static typeface *default_typeface(void)
{
    static typeface *t;
    if (!t) t = typeface_make("sans-serif", 0, 400, false);
    return t;
}

/* ---------------------------------------------------------------------------------------------------- outlines */

typedef struct path_out {
    float *v;
    int n, cap;
    float ox, oy, scale, sx, skew;               /* a font unit's point (x, y up) to the drawing's */
    float cur_x, cur_y;                          /* the last point, in font units */
    bool open;
} path_out;

static void put(path_out *p, float a)
{
    if (p->n == p->cap) {
        p->cap = p->cap ? p->cap * 2 : 1024;
        p->v = (float *)realloc(p->v, sizeof(float) * (size_t)p->cap);
    }
    p->v[p->n++] = a;
}

static void put_point(path_out *p, float fx, float fy)
{
    float y = -fy * p->scale;
    put(p, p->ox + fx * p->scale * p->sx + p->skew * y);
    put(p, p->oy + y);
}

static int o_move(const FT_Vector *to, void *user)
{
    path_out *p = (path_out *)user;
    if (p->open) put(p, MEGLER_GFX_PATH_CLOSE);
    put(p, MEGLER_GFX_PATH_MOVE);
    put_point(p, (float)to->x, (float)to->y);
    p->cur_x = (float)to->x;
    p->cur_y = (float)to->y;
    p->open = true;
    return 0;
}

static int o_line(const FT_Vector *to, void *user)
{
    path_out *p = (path_out *)user;
    put(p, MEGLER_GFX_PATH_LINE);
    put_point(p, (float)to->x, (float)to->y);
    p->cur_x = (float)to->x;
    p->cur_y = (float)to->y;
    return 0;
}

static int o_conic(const FT_Vector *c, const FT_Vector *to, void *user)
{
    path_out *p = (path_out *)user;
    put(p, MEGLER_GFX_PATH_QUAD);
    put_point(p, (float)c->x, (float)c->y);
    put_point(p, (float)to->x, (float)to->y);
    p->cur_x = (float)to->x;
    p->cur_y = (float)to->y;
    return 0;
}

static int o_cubic(const FT_Vector *a, const FT_Vector *b, const FT_Vector *to, void *user)
{
    path_out *p = (path_out *)user;
    put(p, MEGLER_GFX_PATH_CUBIC);
    put_point(p, (float)a->x, (float)a->y);
    put_point(p, (float)b->x, (float)b->y);
    put_point(p, (float)to->x, (float)to->y);
    p->cur_x = (float)to->x;
    p->cur_y = (float)to->y;
    return 0;
}

/* The run's outlines from (x, y) on the baseline, aligned as the paint says, into p. Under g_ft_lock. */
static void outlines(const glyph_at *glyphs, int n, float width, float x, float y, const megler_gfx_paint *paint, typeface *t, path_out *p)
{
    static const FT_Outline_Funcs funcs = { o_move, o_line, o_conic, o_cubic, 0, 0 };
    float sx = paint->text_scale_x > 0 ? paint->text_scale_x : 1.0f, skew = paint->text_skew_x;
    int i;
    if (paint->text_align == MEGLER_GFX_ALIGN_CENTER) x -= width / 2;
    else if (paint->text_align == MEGLER_GFX_ALIGN_RIGHT) x -= width;
    if (t && t->fake_italic) skew -= 0.25f;
    for (i = 0; i < n; i++) {
        const glyph_at *g = &glyphs[i];
        if (!g->ink || !g->f || g->f->pics) continue;
        if (FT_Load_Glyph(g->f->ft, g->glyph, FT_LOAD_NO_SCALE | FT_LOAD_NO_HINTING | FT_LOAD_NO_BITMAP | FT_LOAD_IGNORE_TRANSFORM) != 0) continue;
        if (g->f->ft->glyph->format != FT_GLYPH_FORMAT_OUTLINE) continue;
        p->scale = paint->text_size / (float)g->f->em;
        p->sx = sx;
        p->skew = skew;
        p->ox = x + g->x;
        p->oy = y + g->y;
        p->open = false;
        FT_Outline_Decompose(&g->f->ft->glyph->outline, &funcs, p);
        if (p->open) put(p, MEGLER_GFX_PATH_CLOSE);
    }
}

/* -------------------------------------------------------------------------------------------------- the functions */

/* ------------------------------------------------------------------------------------------- glyphs kept as masks */

/*
 * Drawing a run as outlines through the stand-in's path filler cost about 2.6 ms a line of text on the Leap, every frame
 * of a list that scrolls, and was not smooth. Text drawn upright (the matrix scales and moves, no more) is drawn instead as
 * FreeType's own grey masks, each glyph rendered once at its size in pixels -- its width, slant and fake bold with it --
 * and kept, then laid on the canvas by the stand-in (mg_gfx_standin_coverage) through its clip, layers and blend.
 */

typedef struct kept_glyph {
    face *f;
    FT_UInt glyph;
    int size64, sx1024, skew1024, bold;          /* the key */
    int left, top, w, h, pitch;
    uint8_t *mask;
    bool used;
} kept_glyph;

#define KEPT 8192
static kept_glyph g_kept[KEPT];
static int g_nkept;
/* Raised each time every mask goes (the table full): a copy of one kept elsewhere (gpu.c's atlas) is no longer it. */
static unsigned g_kept_gen = 1;

static unsigned kept_hash(face *f, FT_UInt g, int size64, int sx, int skew, int bold)
{
    unsigned h = (unsigned)(uintptr_t)f * 2654435761u ^ g * 40503u ^ (unsigned)size64 * 97u ^ (unsigned)sx * 131u ^ (unsigned)skew * 31u ^ (unsigned)bold;
    return (h ^ (h >> 13)) & (KEPT - 1);
}

/* The mask of a glyph at that size, made once (under g_ft_lock). NULL when FreeType has none. */
static kept_glyph *glyph_mask(face *f, FT_UInt g, int size64, int sx1024, int skew1024, int bold)
{
    unsigned h = kept_hash(f, g, size64, sx1024, skew1024, bold), i;
    kept_glyph *k;
    FT_GlyphSlot slot;
    FT_Matrix m;
    for (i = 0; i < KEPT; i++) {
        k = &g_kept[(h + i) & (KEPT - 1)];
        if (!k->used) break;
        if (k->f == f && k->glyph == g && k->size64 == size64 && k->sx1024 == sx1024 && k->skew1024 == skew1024 && k->bold == bold) return k;
    }
    if (g_nkept > KEPT * 3 / 4) {
        /* (Full: all of them go, and the ones on the screen are made again.) */
        for (i = 0; i < KEPT; i++) {
            free(g_kept[i].mask);
            g_kept[i].mask = NULL;
            g_kept[i].used = false;
        }
        g_nkept = 0;
        g_kept_gen++;
        k = &g_kept[h];
    }
    if (FT_Set_Char_Size(f->ft, 0, size64, 72, 72) != 0) return NULL;
    m.xx = (FT_Fixed)sx1024 * 64;
    m.xy = -(FT_Fixed)skew1024 * 64;
    m.yx = 0;
    m.yy = 0x10000;
    FT_Set_Transform(f->ft, &m, NULL);
    if (FT_Load_Glyph(f->ft, g, FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT) != 0) {
        FT_Set_Transform(f->ft, NULL, NULL);
        return NULL;
    }
    slot = f->ft->glyph;
    if (bold && slot->format == FT_GLYPH_FORMAT_OUTLINE) FT_Outline_Embolden(&slot->outline, size64 / 24);
    if (FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) != 0) {
        FT_Set_Transform(f->ft, NULL, NULL);
        return NULL;
    }
    FT_Set_Transform(f->ft, NULL, NULL);
    k->used = true;
    k->f = f;
    k->glyph = g;
    k->size64 = size64;
    k->sx1024 = sx1024;
    k->skew1024 = skew1024;
    k->bold = bold;
    k->left = slot->bitmap_left;
    k->top = slot->bitmap_top;
    k->w = (int)slot->bitmap.width;
    k->h = (int)slot->bitmap.rows;
    k->pitch = k->w;
    k->mask = NULL;
    if (k->w > 0 && k->h > 0 && slot->bitmap.pixel_mode == FT_PIXEL_MODE_GRAY) {
        int r;
        k->mask = (uint8_t *)malloc((size_t)k->w * (size_t)k->h);
        for (r = 0; k->mask && r < k->h; r++)
            memcpy(k->mask + (size_t)r * (size_t)k->w, slot->bitmap.buffer + (ptrdiff_t)r * slot->bitmap.pitch, (size_t)k->w);
    }
    g_nkept++;
    return k;
}

/*
 * The run's glyphs as masks under the matrix `m`, each handed to `fn` with where it goes on the canvas, in pixels: when the
 * matrix is upright and the paint fills; false otherwise, nothing handed (under g_ft_lock).
 */
static bool run_masks(const glyph_at *glyphs, int n, float width, float x, float y, const megler_gfx_paint *paint, typeface *t, const float *m,
                      player_glyph_fn fn, player_picture_fn pictures, void *user)
{
    float scale, sx = paint->text_scale_x > 0 ? paint->text_scale_x : 1.0f, skew = paint->text_skew_x;
    int i, size64, bold;
    if (paint->style != MEGLER_GFX_FILL) return false;
    if (m[1] != 0 || m[3] != 0 || m[0] <= 0 || m[4] <= 0 || fabsf(m[0] - m[4]) > 0.001f * m[0]) return false;
    scale = m[0];
    size64 = (int)lroundf(paint->text_size * scale * 64);
    if (size64 < 64 || size64 > 512 * 64) return false;
    if (t->fake_italic) skew -= 0.25f;
    bold = ((paint->flags & MEGLER_GFX_FAKE_BOLD) || t->fake_bold) ? 1 : 0;
    if (paint->text_align == MEGLER_GFX_ALIGN_CENTER) x -= width / 2;
    else if (paint->text_align == MEGLER_GFX_ALIGN_RIGHT) x -= width;
    for (i = 0; i < n; i++) {
        const glyph_at *g = &glyphs[i];
        kept_glyph *k;
        int px, py;
        if (!g->ink || !g->f) continue;
        if (g->f->pics) {
            megler_gfx_image im;
            float l, tp, w, h, em = paint->text_size * scale;
            if (!pictures_box(g->f->pics, g->glyph, &l, &tp, &w, &h)) continue;
            im.width = (int)lroundf(w * em * sx);
            im.height = (int)lroundf(h * em);
            im.stride = im.width * 4;
            im.pixels = pictures_image(g->f->pics, g->glyph, im.width, im.height, &im.id, &im.version);
            if (im.pixels) pictures(user, &im, (int)floorf(m[0] * (x + g->x) + m[2] + l * em * sx + 0.5f), (int)floorf(m[4] * (y + g->y) + m[5] - tp * em + 0.5f));
            continue;
        }
        k = glyph_mask(g->f, g->glyph, size64, (int)lroundf(sx * 1024), (int)lroundf(skew * 1024), bold);
        if (!k || !k->mask) continue;
        px = (int)floorf(m[0] * (x + g->x) + m[2] + 0.5f) + k->left;
        py = (int)floorf(m[4] * (y + g->y) + m[5] + 0.5f) - k->top;
        fn(user, k, g_kept_gen, k->mask, k->w, k->h, k->pitch, px, py);
    }
    return true;
}

typedef struct coverage_to {
    void *canvas, *shader;
    const megler_gfx_paint *paint;
    const float *m;
} coverage_to;

static void coverage_glyph(void *user, const void *key, unsigned gen, const uint8_t *mask, int w, int h, int pitch, int px, int py)
{
    coverage_to *c = (coverage_to *)user;
    (void)key;
    (void)gen;
    mg_gfx_standin_coverage(c->canvas, mask, w, h, pitch, px, py, c->paint, c->shader);
}

/* A picture among the text: its paint's alpha, filter and blend are a bitmap's, its colour and shader nothing to it. */
static megler_gfx_paint picture_paint(const megler_gfx_paint *paint)
{
    megler_gfx_paint q = *paint;
    q.style = MEGLER_GFX_FILL;
    q.shadow_radius = 0;
    q.flags |= MEGLER_GFX_FILTER_BITMAP;
    return q;
}

static void coverage_picture(void *user, const megler_gfx_image *im, int px, int py)
{
    coverage_to *c = (coverage_to *)user;
    const megler_gfx_paint q = picture_paint(c->paint);
    const float src[4] = { 0, 0, (float)im->width, (float)im->height };
    const float dst[4] = { ((float)px - c->m[2]) / c->m[0], ((float)py - c->m[5]) / c->m[4], ((float)(px + im->width) - c->m[2]) / c->m[0],
                           ((float)(py + im->height) - c->m[5]) / c->m[4] };
    g_base.draw_bitmap(g_base.user, c->canvas, im, src, dst, &q);
}

/* The pictures of a run that is not drawn as masks -- turned, very large, its letters stroked: the font's own, under the canvas's matrix. */
static void draw_pictures(void *canvas, const glyph_at *glyphs, int n, float width, float x, float y, const megler_gfx_paint *paint)
{
    const float sx = paint->text_scale_x > 0 ? paint->text_scale_x : 1.0f, em = paint->text_size;
    const megler_gfx_paint q = picture_paint(paint);
    int i;
    if (paint->text_align == MEGLER_GFX_ALIGN_CENTER) x -= width / 2;
    else if (paint->text_align == MEGLER_GFX_ALIGN_RIGHT) x -= width;
    for (i = 0; i < n; i++) {
        const glyph_at *g = &glyphs[i];
        megler_gfx_image im;
        float l, tp, w, h, src[4], dst[4];
        if (!g->ink || !g->f || !g->f->pics || !pictures_box(g->f->pics, g->glyph, &l, &tp, &w, &h)) continue;
        im.width = 136;
        im.height = (int)lroundf(136 * h / w);
        im.stride = im.width * 4;
        im.pixels = pictures_image(g->f->pics, g->glyph, im.width, im.height, &im.id, &im.version);
        if (!im.pixels) continue;
        src[0] = src[1] = 0;
        src[2] = (float)im.width;
        src[3] = (float)im.height;
        dst[0] = x + g->x + l * em * sx;
        dst[1] = y + g->y - tp * em;
        dst[2] = dst[0] + w * em * sx;
        dst[3] = dst[1] + h * em;
        g_base.draw_bitmap(g_base.user, canvas, &im, src, dst, &q);
    }
}

/* The run as masks, when the canvas draws upright and the paint fills: true when it was drawn so (under g_ft_lock). */
static bool draw_masks(void *canvas, const glyph_at *glyphs, int n, float width, float x, float y, const megler_gfx_paint *paint, typeface *t,
                       void *shader)
{
    float m[6];
    coverage_to c;
    if (!mg_gfx_standin_matrix(canvas, m)) return false;
    c.canvas = canvas;
    c.shader = shader;
    c.paint = paint;
    c.m = m;
    return run_masks(glyphs, n, width, x, y, paint, t, m, coverage_glyph, coverage_picture, &c);
}

bool player_gfx_text_masks(const uint16_t *text, int count, float x, float y, const megler_gfx_paint *paint, void *tf, const float *m,
                           player_glyph_fn fn, player_picture_fn pictures, void *user)
{
    typeface *t = tf ? (typeface *)tf : default_typeface();
    bool done;
    LAY_OUT_BEGIN(text, count, paint, t);
    done = run_masks(glyphs, n, width, x, y, paint, t, m, fn, pictures, user);
    LAY_OUT_END();
    return done;
}

static void MEGLER_CB t_draw_text(void *user, void *canvas, const uint16_t *text, int count, float x, float y, const megler_gfx_paint *paint,
                                  void *tf, void *shader)
{
    path_out p;
    typeface *t = tf ? (typeface *)tf : default_typeface();
    bool done;
    memset(&p, 0, sizeof(p));
    {
        LAY_OUT_BEGIN(text, count, paint, t);
        done = draw_masks(canvas, glyphs, n, width, x, y, paint, t, shader);
        if (!done) {
            outlines(glyphs, n, width, x, y, paint, t, &p);
            draw_pictures(canvas, glyphs, n, width, x, y, paint);
        }
        LAY_OUT_END();
    }
    if (p.n) {
        megler_gfx_paint q = *paint;
        /* Bold the face lacks, and the paint's fake bold: the outline stroked as well, about text_size / 24 wide all told. */
        if ((paint->flags & MEGLER_GFX_FAKE_BOLD) || t->fake_bold) {
            if (q.style == MEGLER_GFX_FILL) {
                q.style = MEGLER_GFX_FILL_AND_STROKE;
                q.stroke_width = paint->text_size / 24;
            } else {
                q.stroke_width += paint->text_size / 24;
            }
            q.join = 0;
        }
        g_base.draw_path(user, canvas, p.v, p.n, MEGLER_GFX_WINDING, &q, shader);
    }
    free(p.v);
}

static float MEGLER_CB t_measure(void *user, const uint16_t *text, int count, const megler_gfx_paint *paint, void *t)
{
    float w;
    (void)user;
    {
        LAY_OUT_BEGIN(text, count, paint, t);
        (void)n;
        w = width;
        LAY_OUT_END();
    }
    return w;
}

/* How many of the run's characters no font of Android's or the phone's has (megler.h, text_missing): an app asks so for each
   emoji newer than the phone, and draws the picture with a font of its own then. */
static int MEGLER_CB t_missing(void *user, const uint16_t *text, int count, const megler_gfx_paint *paint, void *t)
{
    int i, missing = 0;
    (void)user;
    {
        LAY_OUT_BEGIN(text, count, paint, t);
        (void)width;
        for (i = 0; i < n; i++) missing += glyphs[i].ink && !glyphs[i].glyph;
        LAY_OUT_END();
    }
    return missing;
}

static void MEGLER_CB t_widths(void *user, const uint16_t *text, int count, const megler_gfx_paint *paint, void *t, float *out)
{
    int i;
    (void)user;
    for (i = 0; i < count; i++) out[i] = 0;
    {
        LAY_OUT_BEGIN(text, count, paint, t);
        (void)width;
        for (i = 0; i < n; i++) out[glyphs[i].unit] += glyphs[i].advance;
        LAY_OUT_END();
    }
}

static float MEGLER_CB t_metrics(void *user, const megler_gfx_paint *paint, void *tf, float *out)
{
    typeface *t = tf ? (typeface *)tf : default_typeface();
    FT_Face f;
    float s;
    (void)user;
    if (!t->main) {
        memset(out, 0, sizeof(float) * 5);
        return 0;
    }
    f = t->main->ft;
    s = paint->text_size / (float)f->units_per_EM;
    out[1] = -(float)f->ascender * s;
    out[2] = -(float)f->descender * s;
    out[0] = -(float)f->bbox.yMax * s;
    out[3] = -(float)f->bbox.yMin * s;
    if (out[0] > out[1]) out[0] = out[1];
    if (out[3] < out[2]) out[3] = out[2];
    out[4] = (float)(f->height - (f->ascender - f->descender)) * s;
    if (out[4] < 0) out[4] = 0;
    return -out[1] + out[2] + out[4];
}

static void MEGLER_CB t_bounds(void *user, const uint16_t *text, int count, const megler_gfx_paint *paint, void *tf, float *out)
{
    path_out p;
    typeface *t = tf ? (typeface *)tf : default_typeface();
    megler_gfx_paint q = *paint;
    float pics[4] = { 1e30f, 1e30f, -1e30f, -1e30f };
    int i;
    (void)user;
    memset(&p, 0, sizeof(p));
    q.text_align = MEGLER_GFX_ALIGN_LEFT;
    {
        LAY_OUT_BEGIN(text, count, &q, t);
        outlines(glyphs, n, width, 0, 0, &q, t, &p);
        for (i = 0; i < n; i++) {
            const glyph_at *g = &glyphs[i];
            const float sx = q.text_scale_x > 0 ? q.text_scale_x : 1.0f;
            float l, tp, w, h;
            if (!g->ink || !g->f || !g->f->pics || !pictures_box(g->f->pics, g->glyph, &l, &tp, &w, &h)) continue;
            l = g->x + l * q.text_size * sx;
            tp = g->y - tp * q.text_size;
            if (l < pics[0]) pics[0] = l;
            if (tp < pics[1]) pics[1] = tp;
            if (l + w * q.text_size * sx > pics[2]) pics[2] = l + w * q.text_size * sx;
            if (tp + h * q.text_size > pics[3]) pics[3] = tp + h * q.text_size;
        }
        LAY_OUT_END();
    }
    out[0] = out[1] = out[2] = out[3] = 0;
    if (p.n) {
        /* (The box of the points, control points included: as wide as the ink or a little wider.) */
        float l = 1e30f, tp = 1e30f, r = -1e30f, b = -1e30f, grow = 0;
        i = 0;
        while (i < p.n) {
            int verb = (int)p.v[i++], k, pts = verb == MEGLER_GFX_PATH_MOVE || verb == MEGLER_GFX_PATH_LINE ? 1 : verb == MEGLER_GFX_PATH_QUAD ? 2 : verb == MEGLER_GFX_PATH_CUBIC ? 3 : 0;
            for (k = 0; k < pts; k++, i += 2) {
                if (p.v[i] < l) l = p.v[i];
                if (p.v[i] > r) r = p.v[i];
                if (p.v[i + 1] < tp) tp = p.v[i + 1];
                if (p.v[i + 1] > b) b = p.v[i + 1];
            }
        }
        if ((paint->flags & MEGLER_GFX_FAKE_BOLD) || t->fake_bold) grow += paint->text_size / 48;
        if (paint->style != MEGLER_GFX_FILL) grow += paint->stroke_width / 2;
        out[0] = l - grow;
        out[1] = tp - grow;
        out[2] = r + grow;
        out[3] = b + grow;
    }
    if (pics[2] > pics[0]) {
        out[0] = p.n && out[0] < pics[0] ? out[0] : pics[0];
        out[1] = p.n && out[1] < pics[1] ? out[1] : pics[1];
        out[2] = p.n && out[2] > pics[2] ? out[2] : pics[2];
        out[3] = p.n && out[3] > pics[3] ? out[3] : pics[3];
    }
    free(p.v);
}

static bool line_break_after(uint16_t c) { return c == ' ' || c == 0x3000 || c == '-' || c == 0x2010 || (c >= 0x2E80 && c <= 0x9FFF); }

static int MEGLER_CB t_break(void *user, const uint16_t *text, int count, float max_width, const megler_gfx_paint *paint, void *t, bool words)
{
    int fit = 0, word_fit = -1, i, lf = count;
    (void)user;
    for (i = 0; i < count; i++)
        if (text[i] == '\n') {
            lf = i;
            break;
        }
    if (glyphs_room(text, count, paint) > count) {
        /* (Shaped: its glyphs stand from left to right, a line is filled in the order it is read.) */
        float *advance = (float *)calloc((size_t)count + 1, sizeof(float)), pen = 0;
        int *reach = (int *)calloc((size_t)count + 1, sizeof(int));
        LAY_OUT_BEGIN(text, count, paint, t);
        (void)width;
        for (i = 0; advance && reach && i < n; i++) {
            advance[glyphs[i].unit] += glyphs[i].advance;
            reach[glyphs[i].unit] = glyphs[i].units;
        }
        LAY_OUT_END();
        for (i = 0; advance && reach && i < count && i < lf; i += reach[i] > 0 ? reach[i] : 1) {
            const int end = i + (reach[i] > 0 ? reach[i] : 1);
            pen += advance[i];
            if (pen > max_width + 0.01f && text[i] != ' ') break;
            fit = end;
            if (words && line_break_after(text[end - 1])) word_fit = end;
        }
        free(advance);
        free(reach);
    } else {
        LAY_OUT_BEGIN(text, count, paint, t);
        (void)width;
        for (i = 0; i < n; i++) {
            const glyph_at *g = &glyphs[i];
            int end = g->unit + g->units;
            if (g->unit >= lf) break;
            /* Spaces at a line's end do not count against its width. */
            if (g->x - (paint->letter_spacing * paint->text_size) / 2 + g->advance > max_width + 0.01f && text[g->unit] != ' ') break;
            fit = end;
            if (words && line_break_after(text[g->unit])) word_fit = end;
        }
        LAY_OUT_END();
    }
    if (lf < count && fit >= lf) return lf + 1;
    if (words && fit < count && word_fit > 0) return word_fit;
    return fit;
}

typedef struct sink_path { megler_gfx_write write; void *sink; } sink_path;

static bool MEGLER_CB t_path(void *user, const uint16_t *text, int count, float x, float y, const megler_gfx_paint *paint, void *tf,
                             megler_gfx_write write, void *sink)
{
    path_out p;
    typeface *t = tf ? (typeface *)tf : default_typeface();
    bool ok = true;
    (void)user;
    memset(&p, 0, sizeof(p));
    {
        LAY_OUT_BEGIN(text, count, paint, t);
        outlines(glyphs, n, width, x, y, paint, t, &p);
        LAY_OUT_END();
    }
    if (p.n) ok = write(sink, p.v, sizeof(float) * (size_t)p.n);
    free(p.v);
    return ok;
}

static void *MEGLER_CB t_create(void *user, const char *family, int generic, int weight, bool italic)
{
    typeface *t;
    (void)user;
    pthread_mutex_lock(&g_ft_lock);
    t = typeface_make(family, generic, weight, italic);
    pthread_mutex_unlock(&g_ft_lock);
    return t;
}

static void *MEGLER_CB t_derive(void *user, void *tf, int weight, bool italic)
{
    typeface *base = tf ? (typeface *)tf : default_typeface(), *t;
    (void)user;
    pthread_mutex_lock(&g_ft_lock);
    if (base->main && base->main->data) {
        /* An app's own face at another weight or slant: the same file, made bold or slanted at drawing. */
        t = (typeface *)calloc(1, sizeof(*t));
        *t = *base;
        t->weight = weight;
        t->italic = italic;
        t->fake_bold = weight >= 600 && !(base->main->ft->style_flags & FT_STYLE_FLAG_BOLD);
        t->fake_italic = italic && !(base->main->ft->style_flags & FT_STYLE_FLAG_ITALIC);
    } else {
        t = typeface_make(base->family, base->generic, weight, italic);
    }
    pthread_mutex_unlock(&g_ft_lock);
    return t;
}

/* A face of a font file's bytes; `copy`: they are the face's own, to be freed with it, NULL where they stay as long as the process. */
static typeface *t_of_bytes(const void *data, size_t size, void *copy)
{
    typeface *t = NULL;
    face *f;
    pthread_mutex_lock(&g_ft_lock);
    f = face_open(NULL, data, size);
    if (f) {
        f->data = copy;
        t = (typeface *)calloc(1, sizeof(*t));
        t->main = f;
        t->weight = (f->ft->style_flags & FT_STYLE_FLAG_BOLD) ? 700 : 400;
        t->italic = (f->ft->style_flags & FT_STYLE_FLAG_ITALIC) != 0;
        snprintf(t->family, sizeof(t->family), "%s", f->ft->family_name ? f->ft->family_name : "app");
    }
    pthread_mutex_unlock(&g_ft_lock);
    return t;
}

static void *MEGLER_CB t_from_data(void *user, const void *data, size_t size)
{
    void *copy = malloc(size);
    typeface *t;
    (void)user;
    if (!copy) return NULL;
    memcpy(copy, data, size);
    t = t_of_bytes(copy, size, copy);
    if (!t) free(copy);
    return t;
}

/* Bytes that stay where they are, a view of a file: FreeType reads of them what is drawn, and nobody copies 4.6 MB of Google Sans. */
static void *MEGLER_CB t_from_kept(void *user, const void *data, size_t size)
{
    (void)user;
    return t_of_bytes(data, size, NULL);
}

void player_gfx_fonts(const char *android_root)
{
    snprintf(g_fonts, sizeof(g_fonts), "%s/fonts", android_root ? android_root : ".");
}

static bool (MEGLER_CB *g_decode)(void *user, const void *data, size_t size, void *pixels, int width, int height, int stride);
static void *g_decode_user;
static bool decode_picture(const void *png, size_t size, void *pixels, int w, int h, int stride)
{
    return g_decode && g_decode(g_decode_user, png, size, pixels, w, h, stride);
}

megler_gfx_host player_gfx_host(void)
{
    megler_gfx_host h;
    g_base = *mg_gfx_standin();
    /* (Its PDF files are the tests' own, a page of colours for a file that is none: an app's are read by PDFium, megler.Pdfium.) */
    g_base.pdf_open = NULL;
    g_base.pdf_page = NULL;
    g_base.pdf_draw = NULL;
    g_base.pdf_close = NULL;
    /* (Its shapes, clips and pictures smooth -- smooth.c --, and so what the text asks of it: turned, stroked, very large.) */
    player_smooth_host(&g_base);
    /* (The core flushes a canvas before its memory is read, as the contract says: a window's clear and the black under a
       video wait, and are not written where the video's opaque picture covers them -- TikTok Lite's every frame.) */
    mg_gfx_standin_defer_fills(true);
    pthread_mutex_lock(&g_ft_lock);
    default_typeface();
    pthread_mutex_unlock(&g_ft_lock);
    h = g_base;
    h.draw_text = t_draw_text;
    h.text_measure = t_measure;
    h.text_missing = t_missing;
    h.text_metrics = t_metrics;
    h.text_bounds = t_bounds;
    h.text_break = t_break;
    h.text_widths = t_widths;
    h.text_path = t_path;
    h.typeface_create = t_create;
    h.typeface_derive = t_derive;
    h.typeface_from_data = t_from_data;
    h.typeface_from_kept = t_from_kept;
    /* (pictures: JPEG, GIF and BMP by the phone's libraries, the rest the stand-in's -- images.c) */
    player_images_host(&h);
    /* (gradients of the player's own, drawn through the stand-in point by point -- shaders.c) */
    player_shaders_host(&h);
    /* (An emoji's picture is a PNG: decoded as an app's own are.) */
    g_decode = h.image_decode;
    g_decode_user = h.user;
    pictures_decode = decode_picture;
    return h;
}

/* ------------------------------------------------------------------------------------ what the drawing costs */

/*
 * The drawing calls timed (flag file <data>/flags/gfx-times there or MEGLER_GFX_TIMES set): calls and milliseconds of each
 * kind, said every three seconds while something is drawn.
 */
enum { T_TEXT, T_PATH, T_RECT, T_RRECT, T_OVAL, T_BITMAP, T_COLOR, T_LAYER, T_CANVAS, T_MEASURE, T_RESTORE, T_COUNT };
static const char *const k_tnames[T_COUNT] = { "text", "path", "rect", "round rect", "oval", "bitmap", "color", "layer", "canvas", "measure", "restore" };
static volatile long long g_tns[T_COUNT];
static volatile int g_tcalls[T_COUNT];
static long long g_tsaid;

static long long tnow(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long long)t.tv_sec * 1000000000ll + t.tv_nsec;
}

/*
 * With the flag gfx-dump in the shared folder too: once, about 60 s after its drawing began, the next 300 drawing calls said one by
 * one with what they drew and their microseconds -- a frame of TikTok's feed call by call.
 */
static volatile int g_dump_left, g_dump_blocks;
static __thread char t_desc[120];

static void tadd(int k, long long t0)
{
    long long now = tnow();
    if (k != T_RESTORE && g_dump_left > 0 && __sync_fetch_and_sub(&g_dump_left, 1) > 0) {
        player_log("gfx call: %s %s %lld us", k_tnames[k], t_desc, (now - t0) / 1000);
        t_desc[0] = 0;
    }
    __sync_fetch_and_add(&g_tns[k], now - t0);
    __sync_fetch_and_add(&g_tcalls[k], 1);
    if (now - g_tsaid > 3000000000ll) {
        char line[600];
        int i, n = 0;
        g_tsaid = now;
        for (i = 0; i < T_COUNT; i++)
            if (g_tcalls[i]) n += snprintf(line + n, sizeof(line) - (size_t)n, "%s %d/%lld ms; ", k_tnames[i], g_tcalls[i], g_tns[i] / 1000000);
        player_log("gfx times (3 s): %s", line);
        if (++g_dump_blocks == 20) {
            struct stat st;
            if (stat("/accounts/1000/shared/misc/megler/flags/gfx-dump", &st) == 0) g_dump_left = 300;
        }
        for (i = 0; i < T_COUNT; i++) {
            g_tcalls[i] = 0;
            g_tns[i] = 0;
        }
    }
}

static megler_gfx_host g_timed;

static void MEGLER_CB w_text(void *u, void *c, const uint16_t *t, int n, float x, float y, const megler_gfx_paint *p, void *tf, void *sh)
{ long long t0 = tnow(); g_timed.draw_text(u, c, t, n, x, y, p, tf, sh); if (g_dump_left > 0) snprintf(t_desc, sizeof(t_desc), "%d units at %.0f,%.0f size %.0f shadow %.1f", n, x, y, p->text_size, p->shadow_radius); tadd(T_TEXT, t0); }
static void MEGLER_CB w_path(void *u, void *c, const float *path, int count, int fill, const megler_gfx_paint *p, void *sh)
{ long long t0 = tnow(); g_timed.draw_path(u, c, path, count, fill, p, sh); if (g_dump_left > 0) snprintf(t_desc, sizeof(t_desc), "%d floats style %d aa %d shader %s colour %08x", count, p->style, p->flags & 1, sh ? "yes" : "no", p->color); tadd(T_PATH, t0); }
/* (A slow call, said with what it drew: the first 60 of more than 4 ms.) */
static volatile int g_slow_said;
static bool slow(long long t0)
{
    return tnow() - t0 > 4000000ll && __sync_fetch_and_add(&g_slow_said, 1) < 60;
}
/* The calling thread's own processor time, to tell a slow call's work from its waits for a core. */
static long long tcpu(void)
{
    struct timespec t;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
    return (long long)t.tv_sec * 1000000000ll + t.tv_nsec;
}
static void MEGLER_CB w_rect(void *u, void *c, float l, float t, float r, float b, const megler_gfx_paint *p, void *sh)
{
    long long t0 = tnow(), c0 = tcpu();
    g_timed.draw_rect(u, c, l, t, r, b, p, sh);
    if (g_dump_left > 0) snprintf(t_desc, sizeof(t_desc), "%.0fx%.0f at %.0f,%.0f shader %s colour %08x blend %d", r - l, b - t, l, t, sh ? player_shader_kind(sh) : "no", p->color, p->blend);
    if (slow(t0))
        player_log("gfx times: rect %.0fx%.0f at %.0f,%.0f: %lld us (%lld of the processor), colour %08x, blend %d, filter %d, shader %s, style %d, flags %x", r - l, b - t, l, t,
                   (tnow() - t0) / 1000, (tcpu() - c0) / 1000, p ? p->color : 0, p ? p->blend : -1, p ? p->filter_mode : -1, sh ? "yes" : "no", p ? p->style : -1, p ? p->flags : 0);
    tadd(T_RECT, t0);
}
static void MEGLER_CB w_rrect(void *u, void *c, float l, float t, float r, float b, float rx, float ry, const megler_gfx_paint *p, void *sh)
{ long long t0 = tnow(); g_timed.draw_round_rect(u, c, l, t, r, b, rx, ry, p, sh); if (g_dump_left > 0) snprintf(t_desc, sizeof(t_desc), "%.0fx%.0f at %.0f,%.0f r %.0f style %d shader %s colour %08x", r - l, b - t, l, t, rx, p->style, sh ? "yes" : "no", p->color); tadd(T_RRECT, t0); }
static void MEGLER_CB w_oval(void *u, void *c, float l, float t, float r, float b, const megler_gfx_paint *p, void *sh)
{ long long t0 = tnow(); g_timed.draw_oval(u, c, l, t, r, b, p, sh); if (g_dump_left > 0) snprintf(t_desc, sizeof(t_desc), "%.0fx%.0f at %.0f,%.0f style %d shader %s colour %08x", r - l, b - t, l, t, p->style, sh ? "yes" : "no", p->color); tadd(T_OVAL, t0); }
static void MEGLER_CB w_bitmap(void *u, void *c, const megler_gfx_image *im, const float *src, const float *dst, const megler_gfx_paint *p)
{
    long long t0 = tnow(), c0 = tcpu();
    g_timed.draw_bitmap(u, c, im, src, dst, p);
    if (g_dump_left > 0) snprintf(t_desc, sizeof(t_desc), "%dx%d to %.0fx%.0f at %.0f,%.0f alpha %u", im ? im->width : 0, im ? im->height : 0, dst ? dst[2] - dst[0] : 0, dst ? dst[3] - dst[1] : 0, dst ? dst[0] : 0, dst ? dst[1] : 0, p ? p->color >> 24 : 0);
    if (slow(t0))
        player_log("gfx times: bitmap %dx%d (%.0f,%.0f %.0fx%.0f of it) to %.0fx%.0f at %.0f,%.0f: %lld us (%lld of the processor), colour %08x, blend %d, flags %x", im ? im->width : 0,
                   im ? im->height : 0, src ? src[0] : 0, src ? src[1] : 0, src ? src[2] - src[0] : 0, src ? src[3] - src[1] : 0, dst ? dst[2] - dst[0] : 0,
                   dst ? dst[3] - dst[1] : 0, dst ? dst[0] : 0, dst ? dst[1] : 0, (tnow() - t0) / 1000, (tcpu() - c0) / 1000, p ? p->color : 0, p ? p->blend : -1, p ? p->flags : 0);
    tadd(T_BITMAP, t0);
}
static void MEGLER_CB w_color(void *u, void *c, uint32_t color, int blend)
{
    static int said;
    long long t0 = tnow();
    g_timed.draw_color(u, c, color, blend);
    if (said < 6) {
        said++;
        player_log("gfx times: draw_color %08x blend %d: %lld us", color, blend, (tnow() - t0) / 1000);
    }
    tadd(T_COLOR, t0);
}
static void MEGLER_CB w_layer(void *u, void *c, const float *b, int alpha, int blend)
{ long long t0 = tnow(); g_timed.save_layer(u, c, b, alpha, blend); if (g_dump_left > 0 && b) snprintf(t_desc, sizeof(t_desc), "%.0fx%.0f at %.0f,%.0f alpha %d blend %d", b[2] - b[0], b[3] - b[1], b[0], b[1], alpha, blend); tadd(T_LAYER, t0); }
static void MEGLER_CB w_restore(void *u, void *c)
{ long long t0 = tnow(); g_timed.restore(u, c); tadd(T_RESTORE, t0); }
static void *MEGLER_CB w_canvas(void *u, void *px, int w, int h, int stride)
{ long long t0 = tnow(); void *c = g_timed.canvas_new(u, px, w, h, stride); tadd(T_CANVAS, t0); return c; }
static float MEGLER_CB w_measure(void *u, const uint16_t *t, int n, const megler_gfx_paint *p, void *tf)
{ long long t0 = tnow(); float r = g_timed.text_measure(u, t, n, p, tf); tadd(T_MEASURE, t0); return r; }

/* The host with its drawing calls timed. */
megler_gfx_host player_gfx_timed(megler_gfx_host h)
{
    g_timed = h;
    h.draw_text = w_text;
    h.draw_path = w_path;
    h.draw_rect = w_rect;
    h.draw_round_rect = w_rrect;
    h.draw_oval = w_oval;
    h.draw_bitmap = w_bitmap;
    h.draw_color = w_color;
    h.save_layer = w_layer;
    h.restore = w_restore;
    h.canvas_new = w_canvas;
    h.text_measure = w_measure;
    return h;
}
