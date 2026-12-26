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
