/* "camera.imenu.row" version 1: a third row above the two rows of the photo i menu, on Nikon Z50II.
 *
 * It is one button: a short label and the name of the item in use. In the i menu, Up from the first row goes to it.
 * There Left, Right and the command dials change the item, OK goes to item 0 ("off") and back, and Down leaves.
 * The camera's own twelve cells, what is stored for them and "Customize i menu" are not touched.
 *
 * The same items can be changed on the shooting screen with the Picture Control button, if the module asks for it.
 *
 * The module says once which items there are and then asks from time to time what the user wants. The name on the
 * screen changes at once; the module is told only when the user has stopped for a moment. */
#ifndef FENESTRA_PORT_IMENU_ROW_H
#define FENESTRA_PORT_IMENU_ROW_H
#include <stdint.h>

#define FX_IMENU_ROW_BINDING "camera.imenu.row"
#define FX_IMENU_ROW_VERSION 1u

enum {
    FX_IMENU_ROW_LABEL = 8u,        /* bytes, the end included; printable ASCII */
    FX_IMENU_ROW_NAME = 32u,
    FX_IMENU_ROW_MAX = 64u,         /* items */
    FX_IMENU_ROW_CHUNK = 16u
};

/* Operations (arg[2]) */
enum {
    FX_IMENU_ROW_LIST = 1u,         /* FxImenuRowList. From offset 0, in order. A new list forgets what the user wanted */
    FX_IMENU_ROW_ASK = 2u,          /* FxImenuRowAsk, the reply is FxImenuRowReply */
    FX_IMENU_ROW_HIDE = 3u,         /* nothing: no row until the next list */
    /* FxImenuRowButton. An addition: a Port that does not have it answers FX_ARGUMENT. Off at the start and after HIDE.
     * While it is on, the Picture Control button does not do on the shooting screen of photos what the camera has it
     * set to: a press is the next item, a long one goes to item 0 and back. Everywhere else it is the camera's. */
    FX_IMENU_ROW_BUTTON = 4u
};

typedef struct {
    uint16_t total, offset, count, active;                  /* active: the item in use */
    char label[FX_IMENU_ROW_LABEL];
    char name[FX_IMENU_ROW_CHUNK][FX_IMENU_ROW_NAME];       /* count of them */
} FxImenuRowList;

typedef struct {
    uint16_t active, busy;          /* the item in use, or the one that is being made ready (busy) */
} FxImenuRowAsk;

typedef struct {
    uint32_t use;                   /* 0: the camera's own function, 1: these items */
} FxImenuRowButton;

enum {
    FX_IMENU_ROW_ENTERED = 1u,      /* the user has gone to the row since the last call */
    FX_IMENU_ROW_CHOSEN = 2u,       /* item is what the user wants */
    FX_IMENU_ROW_FOCUS = 4u         /* the user is on the row */
};
typedef struct {
    uint16_t flags, item;
    uint32_t steps;                 /* keys used on the row, and the button, since the start */
} FxImenuRowReply;

_Static_assert(sizeof(FxImenuRowList) == 528u, "i menu row list ABI");
_Static_assert(sizeof(FxImenuRowAsk) == 4u, "i menu row request ABI");
_Static_assert(sizeof(FxImenuRowButton) == 4u, "i menu row button ABI");
_Static_assert(sizeof(FxImenuRowReply) == 8u, "i menu row reply ABI");
#endif
