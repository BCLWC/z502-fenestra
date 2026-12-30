/* "camera.color.lut" version 1: a 3D colour table for the JPEG pictures that the camera writes.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0, with the Fenestra commercial photography permission (EXCEPTIONS.md).
 *
 * The module reads .cube files, applies its recipe and sends one finished table. The Port puts every pixel of a still
 * picture through that table just before the JPEG encoder gets it. Raw data, the preview inside a raw file, the
 * smallest thumbnail and movies stay as the camera makes them. Nothing is stored: after RESTORE, and when
 * the module stops, faults or closes the binding, the camera encodes its own picture again.
 *
 * A table has grid^3 nodes, red index fastest, then green, then blue. A node is three little endian int16: Y, Cb and Cr
 * of full range BT.601 times 64, Cb and Cr with 128 added first. No value is above COLOR_LUT_VALUE_MAX.
 *
 * Live view shows the camera's own colours until LIVE asks for the table there too. Its colours are near the photo's,
 * not exactly the same, and only what the screen and the viewfinder show changes.
 *
 * The other kind is a grade: settings for the camera's own colour hardware, fitted to a cube by the module. Near the
 * cube, not exact, but without any time per picture or memory, and live view can have it as well. The camera gets the
 * settings while it prepares a photo, together with its own. HEIF pictures and movies stay as they are. Photos get only
 * one of the two: COMMIT of one ends the other.
 *
 * With the domain LIVE a grade is for live view only, whatever the photos have: a table for exact photos and a grade to
 * see about the same before. COMMIT of it changes nothing for photos, except those at high speed (C15, C30 and faster),
 * which get it instead of the table, also while live view is off: a table takes too long there. Without it they get the
 * table. `active_*` go on to tell about photos. It stays
 * until RESTORE or until COMMIT of a grade for photos, which live view then has too.
 *
 * With the flag NEUTRAL a picture that gets a table or a grade is made with the Neutral Picture Control, whatever the user
 * has set, so that a cube always finds the same colours. The setting itself does not change, and pictures without either
 * have it.
 *
 * BEGIN, CHUNK.. in order without gaps, COMMIT. Until COMMIT succeeds the previous table stays in use. FX_BUSY means a
 * picture is being processed, or BEGIN waits for memory of live view: repeat the request. After any other error in CHUNK or COMMIT start
 * again with BEGIN. All messages are little endian, without pointers; reserved fields are zero. */
#ifndef PORT_COLOR_LUT_H
#define PORT_COLOR_LUT_H
#include <stdint.h>
#define COLOR_LUT_NAME "camera.color.lut"
#define COLOR_LUT_VERSION 1u
enum {
    COLOR_LUT_QUERY = 1u,       /* no data. All but CHUNK, LIVE and LOG reply with ColorLutStatus */
    COLOR_LUT_STAGE_BEGIN,      /* ColorLutBegin. FX_CAPABILITY: kind, domain or grid; FX_BUDGET: no memory;
                                   FX_STATE: not installed, see `reason` */
    COLOR_LUT_STAGE_CHUNK,      /* ColorLutChunk, only the bytes in use */
    COLOR_LUT_COMMIT,           /* ColorLutCommit. FX_INTEGRITY: incomplete or damaged */
    COLOR_LUT_RESTORE,          /* no data */
    COLOR_LUT_LIVE,             /* A grade, also one of the domain LIVE: `on` is all there is to it, `built` and `total` are 1, and COMMIT of another
                                   grade keeps it. A table: ColorLutLive, replies with ColorLutLiveStatus. Every request with `on` prepares a part
                                   of the table: repeat it until `built` is `total`, also after each COMMIT. After that it
                                   only asks. BEGIN can end live view when memory is short. FX_STATE: no
                                   table in use, or not installed; FX_BUDGET: no memory. An older Port: FX_ARGUMENT */
    COLOR_LUT_LOG               /* ColorLutLog, replies with ColorLutLogPage, only the entries in use. Never FX_BUSY.
                                   An older Port: FX_ARGUMENT */
};
enum { COLOR_LUT_KIND_3D_YCC = 1u, COLOR_LUT_KIND_GRADE = 2u };     /* bits of `kinds` are 1 << kind */
enum { COLOR_LUT_DOMAIN_PHOTO = 1u, COLOR_LUT_DOMAIN_VIDEO = 2u, COLOR_LUT_DOMAIN_LIVE = 4u };    /* `domains` has all that are possible. LIVE: only a grade */
/* flags. SWAP_CHROMA: the picture holds Cr before Cb, only for a table. NEUTRAL: see above. FX_CAPABILITY: this camera cannot
 * do it, an older Port: FX_ARGUMENT */
enum { COLOR_LUT_SWAP_CHROMA = 1u, COLOR_LUT_NEUTRAL = 2u };
enum { COLOR_LUT_READY = 0u,
       COLOR_LUT_TAKEN,         /* a place holds neither the camera's instruction nor the Port's */
       COLOR_LUT_FAILED };
/* why the last picture was left alone. SLOW is for live view only, which then stays off, without memory, until
 * the next COMMIT or a LIVE with `on` = 0 */
enum { COLOR_LUT_SKIP_NONE = 0u, COLOR_LUT_SKIP_UNREADABLE, COLOR_LUT_SKIP_FORMAT, COLOR_LUT_SKIP_SIZE,
       COLOR_LUT_SKIP_MEMORY, COLOR_LUT_SKIP_LOCKED, COLOR_LUT_SKIP_SLOW };
#define COLOR_LUT_GRID_MIN 2u
#define COLOR_LUT_GRID_MAX 33u
#define COLOR_LUT_GRID_GRADE 1u         /* `grid` and `active_grid` of a grade */
#define COLOR_LUT_NODE_BYTES 6u
#define COLOR_LUT_CHUNK_MAX 636u        /* 106 nodes */
#define COLOR_LUT_VALUE_MAX 16352     /* chroma of 127.5, plus 128 */
typedef struct { uint32_t kind, domain, grid, bytes, flags, reserved; } ColorLutBegin;
typedef struct { uint32_t offset, bytes; uint8_t data[COLOR_LUT_CHUNK_MAX]; } ColorLutChunk;    /* whole nodes; of a grade: an even number of bytes */
/* The whole data of a grade. Layout and meaning are those of z52_mipu_grade_t of z52-fxcore by Wayne-u.
 * Linear RGB times `matrix`, each channel through its `curve`, then in YCbCr with the 32 hue sectors of the camera, sector 0
 * from +Cb towards +Cr: Cb' = a*Cb + b*Cr, Cr' = c*Cb + d*Cr, Y' = Y + e*Cb + f*Cr. */
enum { COLOR_LUT_GRADE_VALID = 1u, COLOR_LUT_GRADE_MONO = 2u };         /* MONO: the matrix leaves no colour */
typedef struct {
    int16_t matrix[9];                  /* times 1024, within +-4095, rows add up to 1024 */
    uint16_t reserved0;
    uint16_t curve[3][65];              /* 0..4095 */
    uint16_t reserved1;
    int16_t chroma[6][32];              /* a..f times 256, within +-511: the registers have 10 bits */
    uint32_t flags;
} ColorLutGrade;
typedef struct { uint32_t crc32, reserved; } ColorLutCommit;            /* CRC-32 (IEEE 802.3) of the whole table */
typedef struct {
    uint32_t reason;                    /* COLOR_LUT_READY.. */
    uint32_t kinds, domains, grid_max;
    uint32_t active_crc32, active_grid; /* grid 0: the camera's own colours */
    uint32_t generation;                /* counts COMMIT and RESTORE that changed something */
    uint32_t staged;                    /* bytes received since BEGIN */
    uint32_t cache_bytes;               /* what makes photos faster; 0: no memory for it, slower */
    uint32_t applied, repeated, skipped;/* pictures; an MPF preview counts as one. repeated: had the table already */
    uint32_t skip;                      /* COLOR_LUT_SKIP_.. */
    uint32_t last_format;               /* format | layout << 16 as the encoder got them, of the last picture */
    uint32_t last_size;                 /* width | height << 16 */
    uint32_t last_us;                   /* time spent on the last applied picture */
} ColorLutStatus;
typedef struct { uint32_t on, reserved; } ColorLutLive;                 /* on: 0 or 1. 0 also gives the memory back, soon */
typedef struct {
    uint32_t reason;                    /* COLOR_LUT_READY.. of the places for live view */
    uint32_t on;                        /* pictures get the table */
    uint32_t built, total;
    uint32_t buffers;
    uint32_t frames, skipped;
    uint32_t skip;                      /* COLOR_LUT_SKIP_.. of the last picture */
    uint32_t last_size, last_us;        /* as in ColorLutStatus */
} ColorLutLiveStatus;
/* The log: one entry each time the camera has encoded a JPEG picture, also with its own colours. It says how long the
 * table took, and the encoder. A photo is more than one entry, since it contains smaller pictures, and the camera encodes
 * one again when the file gets too large. Kept in memory only, the last COLOR_LUT_LOG_KEPT, and nothing is recorded
 * while `on` is 0, which is also so after the module stops, faults or closes the binding. */
enum { COLOR_LUT_LOG_KEPT = 128u, COLOR_LUT_LOG_PAGE = 16u };
enum { COLOR_LUT_PATH_OTHER = 0u, COLOR_LUT_PATH_MAIN, COLOR_LUT_PATH_PREVIEW, COLOR_LUT_PATH_MEDIUM, COLOR_LUT_PATH_SMALL,
       COLOR_LUT_PATH_MAIN_ALT };
enum { COLOR_LUT_MODE_OFF = 0u, COLOR_LUT_MODE_TABLE, COLOR_LUT_MODE_GRADE };
/* `result` is COLOR_LUT_SKIP_.. or one of these. PLAIN: there was no table to use, all is as it should be */
enum { COLOR_LUT_RESULT_REPEATED = 16u, COLOR_LUT_RESULT_PLAIN };
typedef struct { uint32_t on, from; } ColorLutLog;                      /* from: the first number wanted, 0: those from now on */
typedef struct {
    uint32_t number;                    /* from 1, without gaps, goes on after a stop */
    uint32_t start_ms;                  /* since the camera was started */
    uint32_t lut_us, encode_us;         /* time for the table, also for waiting for it, and for the encoder */
    uint32_t size, format;              /* as in ColorLutStatus */
    uint32_t crc32;                     /* of the table or grade in use at that time, 0: none */
    uint32_t buffer;                    /* the same for the same buffer */
    uint16_t graded, not_graded;        /* photos that the colour hardware has got the grade for or not so far, low bits */
    uint8_t path, mode, result, engine;
} ColorLutLogEntry;
typedef struct {
    uint32_t on;
    uint32_t next;                      /* `from` of the next request */
    uint32_t lost;                      /* entries from `from` on that are gone */
    uint32_t count;                     /* COLOR_LUT_LOG_PAGE: there may be more */
    ColorLutLogEntry entry[COLOR_LUT_LOG_PAGE];
} ColorLutLogPage;
_Static_assert(sizeof(ColorLutLog) == 8u && sizeof(ColorLutLogEntry) == 40u && sizeof(ColorLutLogPage) == 656u, "camera.color.lut v1, log");
_Static_assert(sizeof(ColorLutLive) == 8u && sizeof(ColorLutLiveStatus) == 40u, "camera.color.lut v1, live view");
_Static_assert(sizeof(ColorLutBegin) == 24u && sizeof(ColorLutChunk) == 644u && sizeof(ColorLutCommit) == 8u &&
               sizeof(ColorLutStatus) == 64u && sizeof(ColorLutGrade) == 800u, "camera.color.lut v1");
#endif
