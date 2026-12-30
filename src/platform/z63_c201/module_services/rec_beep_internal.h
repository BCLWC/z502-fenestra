/* Internal PCM buffer, integer synthesizer, and sound-slot redirection API shared between
 * rec_beep.c and rec_beep_pcm.c (Port-only, never compiled in Core). */
#ifndef Z502_REC_BEEP_INTERNAL_H
#define Z502_REC_BEEP_INTERNAL_H

#include "services.h"
#include "ms_addrs.h"
#include "port_rec_beep.h"

#define RB_MAX_PCM     ((uint32_t)Z502_RECBEEP_MAX_PCM)
#define RB_ALIGN       ((uint32_t)Z502_RECBEEP_DMA_ALIGN)
#define RB_PLAY_MAX    (((RB_MAX_PCM + RB_ALIGN - 1u) / RB_ALIGN) * RB_ALIGN)
#define RB_BUF_CAP     (RB_PLAY_MAX + 64u)
#define RB_BUILTIN_CAP 32768u
#define RB_RATE_HZ     48000u

enum {
    RECBEEP_SOUND_START = 10u,
    RECBEEP_SOUND_STOP  = 11u
};

int rb_pcm_ensure_builtin(uint32_t tone);
void rb_pcm_refresh_slots(uint32_t tone);
uint32_t rb_pcm_slot_ready(uint32_t slot);
uint32_t rb_pcm_slot_len(uint32_t slot);
uint32_t rb_pcm_custom_mask(void);
FxResult rb_pcm_publish_wav(FxPlatformOwner *owner, uint32_t slot, uint64_t module_addr,
                            uint32_t pcm_bytes, uint32_t tone);
FxResult rb_pcm_stream_op(uint32_t op, const FxServiceRequest *q, uint32_t tone);
void rb_pcm_clear_wav(uint32_t slot, uint32_t tone);
void rb_pcm_stop_slots(void);
void rb_pcm_reset_custom(void);

#endif
