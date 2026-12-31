/* EL1 Pass-2 accelerator for camera.photo.finish (PhotoFX v0.4.0+).
 * Pure C11 integer / 64-bit GPR SWAR (no NEON/FP, safe under -mgeneral-regs-only).
 * Reuses the shared Core 1 dual-strip engine (fx_lut_pair_run) for Y-only grain/mist.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0 */
#ifndef FENESTRA_PHOTO_FX_ACCEL_H
#define FENESTRA_PHOTO_FX_ACCEL_H
#include "fenestra_platform.h"
#include "port_photo_finish.h"

FxResult fx_photo_fx_apply(FxPlatformOwner *owner,
                           uint8_t *y, uint8_t *c,
                           uint32_t y_stride, uint32_t c_stride,
                           uint32_t width, uint32_t height,
                           const FxPhotoFxApply *r);
#endif
