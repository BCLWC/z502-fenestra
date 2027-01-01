/* camera.video.rec_beep v2 PCM buffer, integer quarter-wave sine synthesizer, and
 * slot-10/11 firmware redirection (Nikon Z50II C1.03, zero floating point). */
#include "rec_beep_internal.h"
#include "firmware.h"
#include "fenestra_memory.h"
#include <stdatomic.h>

/* Quarter-wave sine [0..pi/2] scaled to 24000 peak (~-2.7 dBFS, 64 steps + endpoint). */
static const int16_t k_qsin[65] = {
    0,589,1178,1766,2352,2938,3522,4103,4682,5258,5832,6401,6967,7528,8085,8637,
    9184,9726,10261,10791,11314,11830,12338,12840,13334,13819,14297,14766,15225,15676,16117,16549,
    16971,17382,17783,18173,18552,18920,19277,19622,19955,20276,20585,20882,21166,21437,21696,21941,
    22173,22392,22597,22789,22967,23131,23281,23417,23539,23647,23740,23820,23884,23935,23971,23993,
    24000
};

static _Atomic uint32_t s_slot_ready[2];
static _Atomic uint64_t s_slot_ptr[2];
static _Atomic uint32_t s_slot_len[2];

static struct {
    uint8_t *builtin[2];
    uint8_t *pcm[2];
    uint32_t builtin_len[2];
    uint32_t custom_len[2];
    uint32_t builtin_tone;
    uint32_t builtin_valid;
    uint32_t custom_mask;
    uint32_t stream_active[2];
    uint32_t stream_bytes[2];
} s_pcm;

#if defined(__aarch64__) && defined(FX_FREESTANDING)
extern void *fx_port_allocate(uint32_t bytes);
static uint8_t *rb_alloc_builtin_mem(void) { return fx_port_allocate(2u * (RB_BUILTIN_CAP + 64u)); }
static uint8_t *rb_alloc_pcm_mem(uint32_t slot) { (void)slot; return fx_port_allocate(RB_BUF_CAP); }
static uint64_t rb_stock_slot_ptr(uint32_t id) {
    return ((uint64_t (*)(uint32_t))(uintptr_t)Z502_RECBEEP_SLOT_PTR_FN)(id);
}
static uint32_t rb_stock_slot_len(uint32_t id) {
    return ((uint32_t (*)(uint32_t))(uintptr_t)Z502_RECBEEP_SLOT_LEN_FN)(id);
}
#else
extern uint64_t fx_test_rec_beep_slot_ptr(uint32_t id);
extern uint32_t fx_test_rec_beep_slot_len(uint32_t id);
static uint8_t s_host_builtin[2u * (RB_BUILTIN_CAP + 64u)] __attribute__((aligned(64)));
static uint8_t s_host_pcm[2][RB_BUF_CAP] __attribute__((aligned(64)));
static uint8_t *rb_alloc_builtin_mem(void) { return s_host_builtin; }
static uint8_t *rb_alloc_pcm_mem(uint32_t slot) { return s_host_pcm[slot & 1u]; }
static uint64_t rb_stock_slot_ptr(uint32_t id) { return fx_test_rec_beep_slot_ptr(id); }
static uint32_t rb_stock_slot_len(uint32_t id) { return fx_test_rec_beep_slot_len(id); }
#endif

static uint8_t *rb_align64(uint8_t *p) {
    return (uint8_t *)(((uintptr_t)p + 63u) & ~(uintptr_t)63u);
}

static int16_t rb_sine(uint32_t phase16) {
    uint32_t q = (phase16 >> 14) & 3u;
    uint32_t idx = (phase16 >> 8) & 63u;
    int16_t v = (q & 1u) ? k_qsin[64u - idx] : k_qsin[idx];
    return (q & 2u) ? (int16_t)-v : v;
}

static uint32_t rb_append_tone(uint8_t *buf, uint32_t off, uint32_t freq_hz, uint32_t ms) {
    const uint32_t frames = (RB_RATE_HZ * ms) / 1000u;
    const uint32_t ramp = (RB_RATE_HZ * 4u) / 1000u;
    const uint32_t step = (uint32_t)(((uint64_t)freq_hz * 65536u) / RB_RATE_HZ);
    uint32_t phase = 0u;
    for (uint32_t i = 0u; i < frames && off + 4u <= RB_BUILTIN_CAP; ++i, off += 4u) {
        int32_t sample = 0;
        if (freq_hz) {
            sample = rb_sine(phase);
            if (i < ramp) sample = (sample * (int32_t)i) / (int32_t)ramp;
            else if (frames - i <= ramp) sample = (sample * (int32_t)(frames - i)) / (int32_t)ramp;
            phase = (phase + step) & 0xffffu;
        }
        buf[off + 0u] = (uint8_t)(sample & 0xff);
        buf[off + 1u] = (uint8_t)((sample >> 8) & 0xff);
        buf[off + 2u] = buf[off + 0u];
        buf[off + 3u] = buf[off + 1u];
    }
    return off;
}

static uint32_t rb_pad_align(uint8_t *buf, uint32_t bytes, uint32_t cap) {
    uint32_t padded = ((bytes + RB_ALIGN - 1u) / RB_ALIGN) * RB_ALIGN;
    if (padded > cap) padded = (cap / RB_ALIGN) * RB_ALIGN;
    if (padded > bytes) memset(buf + bytes, 0, padded - bytes);
    fw_flush((uint64_t)(uintptr_t)buf, padded);
    return padded;
}

int rb_pcm_ensure_builtin(uint32_t tone) {
    if (!s_pcm.builtin[0]) {
        uint8_t *raw = rb_alloc_builtin_mem();
        if (!raw) return 0;
        s_pcm.builtin[0] = rb_align64(raw);
        s_pcm.builtin[1] = rb_align64(s_pcm.builtin[0] + RB_BUILTIN_CAP);
    }
    if (s_pcm.builtin_valid && s_pcm.builtin_tone == tone) return 1;
    uint32_t n0 = 0u, n1 = 0u;
    uint32_t built = 0u;
    if (tone == FX_Z502_REC_BEEP_TONE_DOUBLE) {
        n0 = rb_append_tone(s_pcm.builtin[0], rb_append_tone(s_pcm.builtin[0], rb_append_tone(s_pcm.builtin[0], 0u, 1400u, 45u), 0u, 30u), 2000u, 55u);
        n1 = rb_append_tone(s_pcm.builtin[1], rb_append_tone(s_pcm.builtin[1], rb_append_tone(s_pcm.builtin[1], 0u, 2000u, 45u), 0u, 30u), 1400u, 55u);
        built = 1u;
    } else if (tone == FX_Z502_REC_BEEP_TONE_SINGLE) {
        n0 = rb_append_tone(s_pcm.builtin[0], 0u, 2000u, 55u);
        n1 = rb_append_tone(s_pcm.builtin[1], 0u, 1400u, 55u);
        built = 1u;
    }
    if (!built) {
        /* CLASSIC (and fallback for CUSTOM when no user WAV is loaded in a slot) */
        n0 = rb_append_tone(s_pcm.builtin[0], 0u, 2000u, 55u);
        n1 = rb_append_tone(s_pcm.builtin[1], rb_append_tone(s_pcm.builtin[1], rb_append_tone(s_pcm.builtin[1], 0u, 1400u, 45u), 0u, 40u), 1400u, 45u);
    }
    s_pcm.builtin_len[0] = rb_pad_align(s_pcm.builtin[0], n0, RB_BUILTIN_CAP);
    s_pcm.builtin_len[1] = rb_pad_align(s_pcm.builtin[1], n1, RB_BUILTIN_CAP);
    s_pcm.builtin_tone = tone;
    s_pcm.builtin_valid = 1u;
    return 1;
}

static void rb_publish_slot(uint32_t slot, uint32_t tone) {
    uint64_t ptr = 0u;
    uint32_t len = 0u;
    if (tone == FX_Z502_REC_BEEP_TONE_CUSTOM &&
        (s_pcm.custom_mask & (1u << slot)) && s_pcm.pcm[slot] && s_pcm.custom_len[slot]) {
        ptr = (uint64_t)(uintptr_t)s_pcm.pcm[slot];
        len = s_pcm.custom_len[slot];
    } else if (s_pcm.builtin[slot] && s_pcm.builtin_len[slot]) {
        ptr = (uint64_t)(uintptr_t)s_pcm.builtin[slot];
        len = s_pcm.builtin_len[slot];
    }
    if (ptr && len) {
        atomic_store_explicit(&s_slot_ptr[slot], ptr, memory_order_release);
        atomic_store_explicit(&s_slot_len[slot], len, memory_order_release);
        atomic_store_explicit(&s_slot_ready[slot], 1u, memory_order_release);
    } else {
        atomic_store_explicit(&s_slot_ready[slot], 0u, memory_order_release);
    }
}

void rb_pcm_refresh_slots(uint32_t tone) {
    if (!rb_pcm_ensure_builtin(tone)) return;
    rb_publish_slot(0u, tone);
    rb_publish_slot(1u, tone);
}

uint32_t rb_pcm_slot_ready(uint32_t slot) {
    return atomic_load_explicit(&s_slot_ready[slot & 1u], memory_order_acquire);
}

uint32_t rb_pcm_slot_len(uint32_t slot) {
    return atomic_load_explicit(&s_slot_len[slot & 1u], memory_order_acquire);
}

uint32_t rb_pcm_custom_mask(void) {
    return s_pcm.custom_mask;
}

FxResult rb_pcm_publish_wav(FxPlatformOwner *owner, uint32_t slot, uint64_t module_addr,
                            uint32_t pcm_bytes, uint32_t tone) {
    if (!s_pcm.pcm[slot]) {
        uint8_t *raw = rb_alloc_pcm_mem(slot);
        if (!raw) return FX_BUDGET;
        s_pcm.pcm[slot] = rb_align64(raw);
    }
    uint8_t *dst = s_pcm.pcm[slot];
    s_pcm.custom_mask &= ~(1u << slot);
    atomic_store_explicit(&s_slot_ready[slot], 0u, memory_order_release);
    FxResult e = fx_platform_module_transfer(owner, module_addr, dst, pcm_bytes, 0u);
    if (e != FX_OK) return e;
    s_pcm.custom_len[slot] = rb_pad_align(dst, pcm_bytes, RB_PLAY_MAX);
    s_pcm.custom_mask |= 1u << slot;
    s_pcm.stream_active[slot] = 0u;
    rb_pcm_refresh_slots(tone);
    return FX_OK;
}

FxResult rb_pcm_stream_op(uint32_t op, const FxServiceRequest *q, uint32_t tone) {
    if (op == FX_Z502_REC_BEEP_OP_WAV_BEGIN) {
        FxZ502RecBeepWavBegin b;
        if (q->bytes != sizeof(b)) return FX_ARGUMENT;
        memcpy(&b, q->data, sizeof(b));
        if (b.slot > FX_Z502_REC_BEEP_SLOT_STOP || b.sample_rate_hz != RB_RATE_HZ ||
            b.channels != 2u || b.bytes_per_frame != 4u) return FX_ARGUMENT;
        if (!s_pcm.pcm[b.slot]) {
            uint8_t *raw = rb_alloc_pcm_mem(b.slot);
            if (!raw) return FX_BUDGET;
            s_pcm.pcm[b.slot] = rb_align64(raw);
        }
        s_pcm.custom_mask &= ~(1u << b.slot);
        s_pcm.custom_len[b.slot] = 0u;
        rb_pcm_refresh_slots(tone);
        s_pcm.stream_active[b.slot] = 1u;
        s_pcm.stream_bytes[b.slot] = 0u;
        return FX_OK;
    }
    if (op == FX_Z502_REC_BEEP_OP_WAV_CHUNK) {
        if (q->bytes < 8u || q->bytes > FX_SERVICE_BYTES || ((q->bytes - 4u) & 3u)) return FX_ARGUMENT;
        uint32_t slot = 0u;
        memcpy(&slot, q->data, sizeof(slot));
        if (slot > FX_Z502_REC_BEEP_SLOT_STOP) return FX_ARGUMENT;
        if (!s_pcm.stream_active[slot] || !s_pcm.pcm[slot]) return FX_STATE;
        const uint32_t n = q->bytes - 4u;
        if (n > RB_MAX_PCM - s_pcm.stream_bytes[slot]) return FX_BOUNDS;
        memcpy(s_pcm.pcm[slot] + s_pcm.stream_bytes[slot], q->data + 4u, n);
        s_pcm.stream_bytes[slot] += n;
        return FX_OK;
    }
    FxZ502RecBeepClearWav c;
    if (q->bytes != sizeof(c)) return FX_ARGUMENT;
    memcpy(&c, q->data, sizeof(c));
    if (c.reserved || c.slot > FX_Z502_REC_BEEP_SLOT_STOP) return FX_ARGUMENT;
    if (!s_pcm.stream_active[c.slot] || !s_pcm.pcm[c.slot]) return FX_STATE;
    const uint32_t pcm_bytes = s_pcm.stream_bytes[c.slot] & ~7u;
    s_pcm.stream_active[c.slot] = 0u;
    s_pcm.stream_bytes[c.slot] = 0u;
    if (pcm_bytes < 8u) return FX_ARGUMENT;
    s_pcm.custom_len[c.slot] = rb_pad_align(s_pcm.pcm[c.slot], pcm_bytes, RB_PLAY_MAX);
    s_pcm.custom_mask |= 1u << c.slot;
    rb_pcm_refresh_slots(tone);
    return FX_OK;
}

void rb_pcm_clear_wav(uint32_t slot, uint32_t tone) {
    if (slot == FX_Z502_REC_BEEP_SLOT_BOTH) {
        s_pcm.custom_mask = 0u;
        s_pcm.custom_len[0] = s_pcm.custom_len[1] = 0u;
        s_pcm.stream_active[0] = s_pcm.stream_active[1] = 0u;
    } else {
        s_pcm.custom_mask &= ~(1u << slot);
        s_pcm.custom_len[slot] = 0u;
        s_pcm.stream_active[slot] = 0u;
    }
    rb_pcm_refresh_slots(tone);
}

void rb_pcm_stop_slots(void) {
    atomic_store_explicit(&s_slot_ready[0], 0u, memory_order_release);
    atomic_store_explicit(&s_slot_ready[1], 0u, memory_order_release);
}

void rb_pcm_reset_custom(void) {
    s_pcm.custom_mask = 0u;
    s_pcm.custom_len[0] = s_pcm.custom_len[1] = 0u;
    s_pcm.stream_active[0] = s_pcm.stream_active[1] = 0u;
}

uint64_t fx_z502_rec_beep_slot_ptr(uint32_t id) {
    if ((id == RECBEEP_SOUND_START || id == RECBEEP_SOUND_STOP) &&
        atomic_load_explicit(&s_slot_ready[id - RECBEEP_SOUND_START], memory_order_acquire))
        return atomic_load_explicit(&s_slot_ptr[id - RECBEEP_SOUND_START], memory_order_acquire);
    return rb_stock_slot_ptr(id);
}

uint32_t fx_z502_rec_beep_slot_len(uint32_t id) {
    if ((id == RECBEEP_SOUND_START || id == RECBEEP_SOUND_STOP) &&
        atomic_load_explicit(&s_slot_ready[id - RECBEEP_SOUND_START], memory_order_acquire))
        return atomic_load_explicit(&s_slot_len[id - RECBEEP_SOUND_START], memory_order_acquire);
    return rb_stock_slot_len(id);
}
