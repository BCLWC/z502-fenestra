/* PIE-safe AArch64 entry gates for Nikon Z50II C1.03 Milestone 2B services.
 * Uses 64-bit indirect jumps so DDR Port placement never overflows b/bl range. */
.text

.macro Z502_PIE_JUMP target
    ldr x16, 99f
    br x16
    .balign 8
99: .quad \target
.endm

.p2align 2
.global fx_z502_lang_menu_gate
.type fx_z502_lang_menu_gate,%function
fx_z502_lang_menu_gate:
    stp x0, x1, [sp, #-16]!
    adrp x1, fx_lang_unlock_active
    add x1, x1, :lo12:fx_lang_unlock_active
    ldar w1, [x1]
    cbnz w1, 1f
    ldp x0, x1, [sp], #16
    cbz w0, 2f
    Z502_PIE_JUMP Z63_LANG_MENU_RESUME
1:  ldp x0, x1, [sp], #16
    Z502_PIE_JUMP Z63_LANG_MENU_RESUME
2:  Z502_PIE_JUMP Z63_LANG_MENU_SKIP
.size fx_z502_lang_menu_gate, .-fx_z502_lang_menu_gate

.p2align 2
.global fx_z502_lang_allow_gate
.type fx_z502_lang_allow_gate,%function
fx_z502_lang_allow_gate:
    stp x0, x1, [sp, #-16]!
    adrp x0, fx_lang_unlock_active
    add x0, x0, :lo12:fx_lang_unlock_active
    ldar w1, [x0]
    cbnz w1, 1f
    ldp x0, x1, [sp], #16
    b.eq 2f
    Z502_PIE_JUMP Z63_LANG_ALLOW_SKIP
1:  ldp x0, x1, [sp], #16
    mov w0, #1
2:  Z502_PIE_JUMP Z63_LANG_ALLOW_RESUME
.size fx_z502_lang_allow_gate, .-fx_z502_lang_allow_gate

.p2align 2
.global fx_z502_lang_init_gate
.type fx_z502_lang_init_gate,%function
fx_z502_lang_init_gate:
    stp x0, x1, [sp, #-16]!
    adrp x0, fx_lang_unlock_active
    add x0, x0, :lo12:fx_lang_unlock_active
    ldar w1, [x0]
    cbnz w1, 1f
    ldp x0, x1, [sp], #16
    b.eq 2f
    Z502_PIE_JUMP Z63_LANG_INIT_SKIP
1:  ldp x0, x1, [sp], #16
2:  Z502_PIE_JUMP Z63_LANG_INIT_RESUME
.size fx_z502_lang_init_gate, .-fx_z502_lang_init_gate

/* === camera.photo.raw_precapture v1 ===
 * Direct-BL gates for the 7 mark sites, keep, restore and the 2 fill sites.
 * Each preserves x1..x17, NZCV, x29 and x30 across its C call and returns to site+4. */
.macro Z502_PC_THUNK_ENTER
    sub sp, sp, #0x180
    stp x1, x2, [sp, #0x00]
    stp x3, x4, [sp, #0x10]
    stp x5, x6, [sp, #0x20]
    stp x7, x8, [sp, #0x30]
    stp x9, x10, [sp, #0x40]
    stp x11, x12, [sp, #0x50]
    stp x13, x14, [sp, #0x60]
    stp x15, x16, [sp, #0x70]
    str x17, [sp, #0x80]
    mrs x17, nzcv
    str x17, [sp, #0x88]
    stp x29, x30, [sp, #0x90]
.endm

.macro Z502_PC_THUNK_LEAVE
    ldp x29, x30, [sp, #0x90]
    ldr x17, [sp, #0x88]
    msr nzcv, x17
    ldr x17, [sp, #0x80]
    ldp x15, x16, [sp, #0x70]
    ldp x13, x14, [sp, #0x60]
    ldp x11, x12, [sp, #0x50]
    ldp x9, x10, [sp, #0x40]
    ldp x7, x8, [sp, #0x30]
    ldp x5, x6, [sp, #0x20]
    ldp x3, x4, [sp, #0x10]
    ldp x1, x2, [sp, #0x00]
    add sp, sp, #0x180
.endm

.p2align 2
.global fx_z502_precapture_mark_gate_0
.type fx_z502_precapture_mark_gate_0,%function
fx_z502_precapture_mark_gate_0:
    Z502_PC_THUNK_ENTER
    mov w3, #0
    bl fx_z502_precapture_mark
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_mark_gate_0, .-fx_z502_precapture_mark_gate_0
.p2align 2
.global fx_z502_precapture_mark_gate_1
.type fx_z502_precapture_mark_gate_1,%function
fx_z502_precapture_mark_gate_1:
    Z502_PC_THUNK_ENTER
    mov w3, #1
    bl fx_z502_precapture_mark
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_mark_gate_1, .-fx_z502_precapture_mark_gate_1
.p2align 2
.global fx_z502_precapture_mark_gate_2
.type fx_z502_precapture_mark_gate_2,%function
fx_z502_precapture_mark_gate_2:
    Z502_PC_THUNK_ENTER
    mov w3, #2
    bl fx_z502_precapture_mark
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_mark_gate_2, .-fx_z502_precapture_mark_gate_2
.p2align 2
.global fx_z502_precapture_mark_gate_3
.type fx_z502_precapture_mark_gate_3,%function
fx_z502_precapture_mark_gate_3:
    Z502_PC_THUNK_ENTER
    mov w3, #3
    bl fx_z502_precapture_mark
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_mark_gate_3, .-fx_z502_precapture_mark_gate_3
.p2align 2
.global fx_z502_precapture_mark_gate_4
.type fx_z502_precapture_mark_gate_4,%function
fx_z502_precapture_mark_gate_4:
    Z502_PC_THUNK_ENTER
    mov w3, #4
    bl fx_z502_precapture_mark
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_mark_gate_4, .-fx_z502_precapture_mark_gate_4
.p2align 2
.global fx_z502_precapture_mark_gate_5
.type fx_z502_precapture_mark_gate_5,%function
fx_z502_precapture_mark_gate_5:
    Z502_PC_THUNK_ENTER
    mov w3, #5
    bl fx_z502_precapture_mark
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_mark_gate_5, .-fx_z502_precapture_mark_gate_5
.p2align 2
.global fx_z502_precapture_mark_gate_6
.type fx_z502_precapture_mark_gate_6,%function
fx_z502_precapture_mark_gate_6:
    Z502_PC_THUNK_ENTER
    mov w3, #6
    bl fx_z502_precapture_mark
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_mark_gate_6, .-fx_z502_precapture_mark_gate_6

.p2align 2
.global fx_z502_precapture_keep_gate
.type fx_z502_precapture_keep_gate,%function
fx_z502_precapture_keep_gate:
    Z502_PC_THUNK_ENTER
    mov x1, x23
    add x2, sp, #0x180
    bl fx_z502_precapture_keep
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_keep_gate, .-fx_z502_precapture_keep_gate

.p2align 2
.global fx_z502_precapture_restore_gate
.type fx_z502_precapture_restore_gate,%function
fx_z502_precapture_restore_gate:
    Z502_PC_THUNK_ENTER
    mov x1, x23
    bl fx_z502_precapture_restore
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_restore_gate, .-fx_z502_precapture_restore_gate

.p2align 2
.global fx_z502_precapture_fill_gate
.type fx_z502_precapture_fill_gate,%function
fx_z502_precapture_fill_gate:
    Z502_PC_THUNK_ENTER
    mov x5, x20
    bl fx_z502_precapture_fill
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_fill_gate, .-fx_z502_precapture_fill_gate

.p2align 2
.global fx_z502_precapture_pre_count_gate
.type fx_z502_precapture_pre_count_gate,%function
fx_z502_precapture_pre_count_gate:
    Z502_PC_THUNK_ENTER
    bl fx_z502_precapture_pre_count
    Z502_PC_THUNK_LEAVE
    ret
.size fx_z502_precapture_pre_count_gate, .-fx_z502_precapture_pre_count_gate

/* UI drawing is entered with the caller's normal AAPCS64 argument frame. */
#ifdef FX_Z502_UI_THEME
.macro Z502_THEME_GATE name, service, next, first:vararg
.p2align 2
.global \name
.type \name,%function
\name:
    sub sp, sp, #80
    stp x0, x1, [sp]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x30, [sp, #64]
    mov x0, sp
    bl \service
    ldp x0, x1, [sp]
    ldp x2, x3, [sp, #16]
    ldp x4, x5, [sp, #32]
    ldp x6, x7, [sp, #48]
    ldp x8, x30, [sp, #64]
    add sp, sp, #80
    \first
    Z502_PIE_JUMP \next
.size \name, .-\name
.endm

Z502_THEME_GATE fx_z502_theme_draw_gate, fx_z502_theme_draw, Z502_THEME_DRAW_RESUME, sub sp, sp, #0x1b0
Z502_THEME_GATE fx_z502_theme_box_gate, fx_z502_theme_box, Z502_THEME_BOX_RESUME, sub sp, sp, #0x40
Z502_THEME_GATE fx_z502_theme_tile_gate, fx_z502_theme_tile, Z502_THEME_COLOUR_FN, nop

.p2align 2
.global fx_z502_theme_erase_gate
.type fx_z502_theme_erase_gate,%function
fx_z502_theme_erase_gate:
    stp x0, x1, [sp, #-16]!
    mov x0, x19
    mov x1, x20
    ldr w2, [sp, #0x3c]
    bl fx_z502_theme_erased
    ldp x0, x1, [sp], #16
    ldp x19, x30, [sp, #0x30]
    Z502_PIE_JUMP Z502_THEME_ERASE_RESUME
.size fx_z502_theme_erase_gate, .-fx_z502_theme_erase_gate

.p2align 2
.global fx_z502_theme_colour_gate
.type fx_z502_theme_colour_gate,%function
fx_z502_theme_colour_gate:
    b fx_z502_theme_colour
.size fx_z502_theme_colour_gate, .-fx_z502_theme_colour_gate
#endif

#ifdef FX_Z502_PHOTO_FINISH
/* A BL, not a replaced prologue. Preserve its link, all arguments and volatile
 * GPRs across the integer-only service. IP0 is the ABI veneer scratch register. */
.p2align 2
.global fx_z502_photo_finish_gate
.type fx_z502_photo_finish_gate,%function
fx_z502_photo_finish_gate:
    stp x0, x1, [sp, #-160]!
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x30, [sp, #144]
    bl fx_z502_photo_finished
    ldp x18, x30, [sp, #144]
    ldp x16, x17, [sp, #128]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8, x9, [sp, #64]
    ldp x6, x7, [sp, #48]
    ldp x4, x5, [sp, #32]
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp], #160
    Z502_PIE_JUMP Z502_PHOTO_STOCK
.size fx_z502_photo_finish_gate, .-fx_z502_photo_finish_gate
#endif
