/*
 * ps3recomp - the windows of the system software that need a person
 *
 * A message with buttons, and a list of saves. A host program that can draw them registers two functions. Without one the
 * modules answer by themselves, as they always did (cellMsgDialog.c, cellSaveData.c).
 *
 * Header only, so that a test of one module links without another file.
 */
#ifndef PS3RECOMP_HOST_UI_H
#define PS3RECOMP_HOST_UI_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

enum { PS3_UI_NOTICE,       /* no buttons: goes away by itself, or with close */
       PS3_UI_OK,           /* answer 0 */
       PS3_UI_YESNO,        /* answer 0 yes, 1 no */
       PS3_UI_LIST };       /* the answer is the row */
#define PS3_UI_LEFT   (-1)  /* the player left without an answer (only with can_leave) */
#define PS3_UI_CLOSED (-2)  /* taken down by the title, or the program is ending */

typedef struct { const char *title, *detail, *when; } ps3_ui_row;       /* UTF-8; detail and when may be NULL */
typedef struct {
    int kind;
    const char* text;       /* UTF-8: the message, or what the list is for */
    int start;              /* the button or the row that is chosen at first */
    int can_leave;
    const ps3_ui_row* rows;
    int count;
} ps3_ui_question;

typedef void (*ps3_ui_done)(int answer, void* arg);     /* called on a thread of the host */
/* Shows the question; everything in it is copied. With `done` it comes back at once, else with the answer. */
typedef int  (*ps3_ui_ask_fn)(const ps3_ui_question* q, ps3_ui_done done, void* arg);
typedef void (*ps3_ui_close_fn)(void);

#if defined(_WIN32)
#  define PS3_UI_ONE __declspec(selectany)
#else
#  define PS3_UI_ONE __attribute__((weak))
#endif
PS3_UI_ONE ps3_ui_ask_fn   ps3_ui_ask   = NULL;
PS3_UI_ONE ps3_ui_close_fn ps3_ui_close = NULL;
PS3_UI_ONE volatile int    ps3_ui_open  = 0;    /* a question is on screen: the keys belong to it */

#ifdef __cplusplus
}
#endif
#endif
