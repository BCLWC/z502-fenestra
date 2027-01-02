/* AAPCS64 bridge for OpenVG vgCreatePath (scale=1.0f, bias=0.0f) from integer-only Port C. */
.text
.p2align 2
.global fx_z63_vg_create_path
.type fx_z63_vg_create_path,%function
fx_z63_vg_create_path:
    mov x16, x0
    mov w0, #0
    mov w1, #3
    fmov s0, #1.0
    fmov s1, wzr
    mov w2, #0
    mov w3, #0
    mov w4, #0xfff
    br x16
.size fx_z63_vg_create_path, .-fx_z63_vg_create_path
