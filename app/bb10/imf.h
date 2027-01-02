/*
 * BlackBerry 10's input method, as a program of its own sees it (libinput_client.so.1): what the NDK leaves out. The order of the
 * functions and what each means is in the open: Qt's plugin for the phone (qtbase 5, qqnxinputcontext_imf.cpp), the phone's own
 * Python wrapper (qnx/imf/input_client) and Passport Tools' terminal (github.com/hedging8563/passport-tools). The numbers of a
 * field's style are read out of the phone's: libbbcascades.so.1 (QnxInputControl::dispatchFocusEvent) makes them, and input_service
 * has a name for each.
 */
#ifndef MEGLER_BB10_IMF_H
#define MEGLER_BB10_IMF_H

#include <stddef.h>
#include <stdint.h>

enum { IMF_KEY = 1, IMF_CARET = 2, IMF_NAVIGATION = 3, IMF_FOCUS = 4, IMF_ACTION = 5 };              /* imf_event.type */
enum { IMF_FOCUS_GAINED = 1, IMF_FOCUS_LOST = 2 };                                                 /* .id of a focus event */
enum { IMF_KEY_DOWN = 1, IMF_KEY_UP = 2, IMF_KEY_REPEAT = 3 };
enum { IMF_UP = 1, IMF_DOWN = 2, IMF_LEFT = 3, IMF_RIGHT = 4 };
enum { IMF_CARET_MOVED = 1 };
/* A field's style: what the input method is to leave alone there, and the kinds of field that are kinds to it. */
#define IMF_NO_COMPLEX 1u
#define IMF_NO_AUTO_TEXT 2u
#define IMF_NO_PREDICTION 4u
#define IMF_NO_CORRECTION 8u
#define IMF_NO_CAPITALS 0x10u
#define IMF_NO_PERIOD 0x20u
#define IMF_NO_MACROS 0x40u
#define IMF_LATIN1 0x80u
#define IMF_STYLE_EMAIL 0x8000000000000000ull

typedef struct imf_event {
    int32_t id;
    uint32_t type;
    int32_t pid, component, transaction, flags, cause;
} imf_event;
typedef struct imf_focus { imf_event e; uint64_t style; uint32_t rest[4]; } imf_focus;
typedef struct imf_key { imf_event e; uint32_t character, key; int32_t meta, sequence; uint64_t time; uint32_t rest[2], source; } imf_key;
typedef struct imf_navigation { imf_event e; int32_t times; } imf_navigation;
typedef struct imf_caret { imf_event e; int32_t was, is; } imf_caret;
typedef struct imf_session { int32_t pid, component; void *user; } imf_session;
typedef struct imf_span { uint64_t what; uint32_t start, end; } imf_span;
typedef struct imf_text { int32_t *s; uint32_t n; imf_span *spans; uint32_t nspans; } imf_text;      /* (characters whole: BB10's wchar_t) */

typedef struct imf_field {
    int32_t (*begin_batch)(imf_session *);
    int32_t (*clear_meta)(imf_session *, int32_t states);
    int32_t (*commit)(imf_session *, imf_text *, int32_t cursor);
    int32_t (*delete_around)(imf_session *, int32_t before, int32_t after);
    int32_t (*end_batch)(imf_session *);
    int32_t (*finish)(imf_session *);
    int32_t (*caps)(imf_session *, int32_t modes);
    int32_t (*position)(imf_session *);
    void *(*extracted)(imf_session *, void *request, int32_t flags);
    imf_text *(*selected)(imf_session *, int32_t flags);
    imf_text *(*after)(imf_session *, int32_t n, int32_t flags);
    imf_text *(*before)(imf_session *, int32_t n, int32_t flags);
    int32_t (*editor_action)(imf_session *, int32_t action);
    int32_t (*fullscreen)(imf_session *, int32_t on);
    int32_t (*send_key)(imf_session *, imf_key *);
    int32_t (*send)(imf_session *, imf_event *);
    int32_t (*send_async)(imf_session *, imf_event *);
    int32_t (*region)(imf_session *, int32_t start, int32_t end);
    int32_t (*compose)(imf_session *, imf_text *, int32_t cursor);
    int32_t (*select)(imf_session *, int32_t start, int32_t end);
    void *candidates, *cursor_offset, *selection;
    int32_t (*is_selected)(imf_session *, int32_t *yes);
    int32_t (*is_all_selected)(imf_session *, int32_t *yes);
    void *most_offset;
} imf_field;

/* The library's: imf_client_init, ictrl_open_session, ictrl_close_session, ictrl_dispatch_event. */
typedef struct imf_library {
    int32_t (*init)(void);
    const imf_session *(*open)(imf_field *);
    void (*close)(imf_session *);
    int32_t (*dispatch)(imf_event *);
} imf_library;

typedef char imf_check_event[sizeof(imf_event) == 28 && offsetof(imf_focus, style) == 32 && sizeof(imf_focus) == 56 ? 1 : -1];
typedef char imf_check_key[offsetof(imf_key, character) == 28 && offsetof(imf_key, sequence) == 40 && offsetof(imf_key, time) == 48 && offsetof(imf_key, source) == 64 && sizeof(imf_key) == 72 ? 1 : -1];
#if UINTPTR_MAX == UINT32_MAX
typedef char imf_check_field[sizeof(imf_field) == 104 && offsetof(imf_field, compose) == 72 && sizeof(imf_text) == 16 ? 1 : -1];
#endif

#endif
