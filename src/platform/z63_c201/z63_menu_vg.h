#ifndef FENESTRA_Z63_MENU_VG_H
#define FENESTRA_Z63_MENU_VG_H

#include "z63_features.h"

enum FxZ63VgKind {
    Z63_VG_NONE = 0u,
    Z63_VG_TOGGLE = 1u,   /* Capsule pill: level 0=Off, 1=On (Amber), 2=Once/Busy (Cyan) */
    Z63_VG_SEGMENTS = 2u, /* Cumulative rounded bar: 0..count lit segments */
    Z63_VG_RADIO = 3u,    /* Exclusive single-lit bar: index 0..count-1 (UINT8_MAX=none) */
    Z63_VG_DOT = 4u       /* Compact active indicator dot (sits left of '>' when has_arrow) */
};

typedef struct {
    uint8_t kind;
    uint8_t count;     /* 2..7 for SEGMENTS/RADIO */
    uint8_t level;     /* TOGGLE: 0/1/2; SEGMENTS: 0..count; RADIO: 0..count-1 or 255; DOT: 0/1 */
    uint8_t accent;    /* 1=vivid Nikon amber (active), 0=muted/secondary */
    uint8_t has_arrow; /* 1=reserve right margin for Nikon '>' submenu chevron */
    uint8_t pad[3];
} FxZ63VgSpec;

uint32_t fx_z63_vg_q4_to_f32(int32_t q4);
void fx_z63_menu_vg_classify(const FxPortState *s, const FxZ63FeatureState *fs,
                             uint32_t row_id, FxZ63VgSpec *out);
void fx_z63_menu_vg_attach_page(FxNativePage *page);
void fx_z63_menu_vg_detach_page(FxNativePage *page);
void fx_z63_menu_vg_detach_current(void);
void fx_z63_menu_vg_detach_all(FxZ63FeatureState *fs);

#endif
