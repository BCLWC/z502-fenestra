/* camera.af.models v2: CRC-32, Z8M1/PCNNP header parser, basename validator, and IPU pool lookup. */
#include "af_models_verify.h"
#include "fenestra_memory.h"

static const uint32_t k_crc_nibble[16] = {
    0x00000000u, 0x1db71064u, 0x3b6e20c8u, 0x26d930acu,
    0x76dc4190u, 0x6b6b51f4u, 0x4db26158u, 0x5005713cu,
    0xedb88320u, 0xf00f9344u, 0xd6d6a3e8u, 0xcb61b38cu,
    0x9b64c2b0u, 0x86d3d2d4u, 0xa00ae278u, 0xbdbdf21cu
};

uint32_t fx_afm_crc32_init(void) { return 0xffffffffu; }

uint32_t fx_afm_crc32_update(uint32_t crc, const void *data, uint32_t bytes)
{
    const uint8_t *p = (const uint8_t *)data;
    for (uint32_t i = 0u; i < bytes; ++i) {
        crc ^= p[i];
        crc = (crc >> 4u) ^ k_crc_nibble[crc & 15u];
        crc = (crc >> 4u) ^ k_crc_nibble[crc & 15u];
    }
    return crc;
}

uint32_t fx_afm_crc32_final(uint32_t crc) { return ~crc; }

uint32_t fx_afm_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t view32(const volatile uint8_t *p, uint32_t at)
{
    return (uint32_t)p[at] | (uint32_t)p[at + 1u] << 8 | (uint32_t)p[at + 2u] << 16 | (uint32_t)p[at + 3u] << 24;
}

static uint64_t view64(const volatile uint8_t *p, uint32_t at)
{
    return (uint64_t)view32(p, at) | (uint64_t)view32(p, at + 4u) << 32;
}

int fx_afm_valid_basename(const char *name)
{
    if (!name || !name[0] || name[0] == '.') return 0;
    uint32_t len = 0u;
    for (; len < AF_MODELS_NAME_BYTES && name[len]; ++len) {
        const unsigned char c = (unsigned char)name[len];
        if (c < 0x20u || c >= 0x7fu) return 0;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|')
            return 0;
        if (c == '.' && len > 0u && name[len - 1u] == '.') return 0;
    }
    return len > 0u && len < AF_MODELS_NAME_BYTES && name[len] == '\0';
}

int fx_afm_parse_header(const uint8_t *buf, uint32_t bytes, FxAfmHeader *out)
{
    static const uint8_t pcnnp_magic[8] = { 'P', 'C', 'N', 'N', 'P', 0u, 0u, 0u };
    if (!buf || !out || bytes < 0x28u) return 0;
    memset(out, 0, sizeof(*out));
    if (bytes >= FX_AFM_Z8M1_HEADER && fx_afm_le32(buf) == FX_AFM_Z8M1_MAGIC) {
        const uint32_t ver = fx_afm_le32(buf + 4u);
        const uint32_t crc = fx_afm_crc32_final(fx_afm_crc32_update(fx_afm_crc32_init(), buf, 0x3cu));
        const uint32_t plen = fx_afm_le32(buf + 0x10u);
        const uint32_t hoff = fx_afm_le32(buf + 0x1cu);
        if (ver != FX_AFM_Z8M1_VERSION || crc != fx_afm_le32(buf + 0x3cu) ||
            hoff < 0x28u || hoff > FX_AFM_PCNNP_PROBE_MAX || plen == 0u || plen > 0x01000000u)
            return 0;
        out->format = AF_MODELS_FMT_Z8M1;
        out->hdr_bytes = FX_AFM_Z8M1_HEADER;
        out->hoff = hoff;
        out->plen = plen;
        out->payload_crc = fx_afm_le32(buf + 0x14u);
        out->model_version = fx_afm_le32(buf + 0x20u);
        out->file_bytes = FX_AFM_Z8M1_HEADER + plen;
        return 1;
    }
    for (uint32_t i = 0u; i < 8u; ++i)
        if (buf[i] != pcnnp_magic[i]) return 0;
    const uint32_t hoff = fx_afm_le32(buf + 0x18u);
    const uint32_t plen = fx_afm_le32(buf + 0x20u);
    if (hoff < 0x28u || hoff > FX_AFM_PCNNP_PROBE_MAX || plen == 0u || plen > 0x01000000u) return 0;
    out->format = AF_MODELS_FMT_PCNNP;
    out->hdr_bytes = hoff;
    out->hoff = hoff;
    out->plen = plen;
    out->file_bytes = hoff + plen;
    return 1;
}

const FxAfModelsStock *fx_afm_stock(const FxAfModelsConfig *cfg, uint32_t slot)
{
    for (uint32_t i = 0u; i < cfg->stock_count; ++i)
        if (cfg->stock[i].slot == slot) return &cfg->stock[i];
    return 0;
}

const FxAfModelsStock *fx_afm_classify_slot(const FxAfModelsConfig *cfg, uint32_t hoff, uint32_t plen)
{
    for (uint32_t i = 0u; i < cfg->stock_count; ++i)
        if (cfg->stock[i].hoff == hoff && cfg->stock[i].plen == plen) return &cfg->stock[i];
    return 0;
}

int fx_afm_path(char *out, uint32_t cap, char drive, const char *dir, const char *name)
{
    uint32_t n = 0u;
    if (!out || !dir || !name || cap < 4u) return 0;
    out[n++] = drive;
    out[n++] = ':';
    out[n++] = '\\';
    for (uint32_t i = 0u; dir[i]; ++i) {
        if (i == 0u && dir[i] == '\\') continue;
        if (n + 1u >= cap) return 0;
        out[n++] = dir[i];
    }
    if (n > 0u && out[n - 1u] != '\\') {
        if (n + 1u >= cap) return 0;
        out[n++] = '\\';
    }
    for (uint32_t i = 0u; name[i]; ++i) {
        if (n + 1u >= cap) return 0;
        out[n++] = name[i];
    }
    out[n] = '\0';
    return 1;
}

int fx_afm_dir_path(char *out, uint32_t cap, char drive, const char *dir)
{
    uint32_t n = 0u;
    if (!out || !dir || cap < 4u) return 0;
    out[n++] = drive;
    out[n++] = ':';
    out[n++] = '\\';
    for (uint32_t i = 0u; dir[i]; ++i) {
        if (i == 0u && dir[i] == '\\') continue;
        if (n + 1u >= cap) return 0;
        out[n++] = dir[i];
    }
    while (n > 3u && out[n - 1u] == '\\') --n;
    out[n] = '\0';
    return 1;
}

static int pcnnp_ok(const volatile uint8_t *h, uint32_t hoff, uint32_t plen)
{
    static const uint8_t magic[8] = { 'P', 'C', 'N', 'N', 'P', 0u, 0u, 0u };
    for (uint32_t i = 0u; i < 8u; ++i)
        if (h[i] != magic[i]) return 0;
    return hoff >= 0x28u && view32(h, 0x18u) == hoff && view32(h, 0x20u) == plen;
}

static uint64_t fnv(uint64_t h, uint64_t v)
{
    for (uint32_t i = 0u; i < 8u; ++i) {
        h ^= (uint8_t)(v >> (8u * i));
        h *= UINT64_C(0x100000001b3);
    }
    return h;
}

static uint64_t ipu_sig(const FxAfmIpu *ipu)
{
    uint64_t h = UINT64_C(0xcbf29ce484222325);
    h = fnv(h, ipu->pool);
    h = fnv(h, ipu->desc);
    h = fnv(h, ipu->ent_tbl);
    h = fnv(h, ipu->load_cnt);
    h = fnv(h, (uint64_t)ipu->pcnnp_off | (uint64_t)ipu->ent_cnt << 32);
    h = fnv(h, (uint64_t)ipu->layout_end);
    return h;
}

static int pool_and_desc(const FxAfModelsConfig *cfg, FxAfmIpu *o)
{
    const volatile uint8_t *p = cfg->ops->view(cfg->load_cnt_va, 4u);
    if (!p) { o->reason = AF_MODELS_ERR_NOT_READY; return 0; }
    o->load_cnt = view32(p, 0u);
    if (o->load_cnt < cfg->min_load) { o->reason = AF_MODELS_ERR_NOT_READY; return 0; }
    p = cfg->ops->view(cfg->mtx_va, 4u);
    if (!p || view32(p, 0u) == 0u) { o->reason = AF_MODELS_ERR_NOT_READY; return 0; }
    p = cfg->ops->view(cfg->pool_ptr_va, 8u);
    if (!p) { o->reason = AF_MODELS_ERR_POOL; return 0; }
    o->pool = view64(p, 0u);
    if ((o->pool & 0xfffu) != 0u || o->pool < cfg->pool_lo || cfg->pool_hi <= cfg->pool_lo ||
        cfg->pool_bytes > cfg->pool_hi - cfg->pool_lo || o->pool > cfg->pool_hi - cfg->pool_bytes) {
        o->reason = AF_MODELS_ERR_POOL;
        return 0;
    }
    p = cfg->ops->view(cfg->desc_ptr_va, 8u);
    if (!p) { o->reason = AF_MODELS_ERR_POOL; return 0; }
    o->desc = view64(p, 0u);
    if ((o->desc & 7u) != 0u || o->desc < o->pool || cfg->desc_bytes > cfg->pool_bytes ||
        o->desc - o->pool > cfg->pool_bytes - cfg->desc_bytes) {
        o->reason = AF_MODELS_ERR_POOL;
        return 0;
    }
    const volatile uint8_t *d = cfg->ops->view(o->desc, cfg->desc_bytes);
    if (!d) { o->reason = AF_MODELS_ERR_POOL; return 0; }
    o->ent_tbl = view64(d, cfg->desc_ent_tbl);
    o->pcnnp_off = view32(d, cfg->desc_pcnnp_off);
    o->ent_cnt = view32(d, cfg->desc_ent_cnt);
    o->layout_end = view32(d, cfg->desc_layout_end);
    const uint64_t table_bytes = (uint64_t)o->ent_cnt * cfg->entry_bytes;
    if (o->ent_cnt < cfg->min_entries || o->ent_cnt > cfg->max_entries || o->pcnnp_off >= cfg->pool_bytes ||
        o->layout_end < o->pcnnp_off || o->layout_end > cfg->pool_bytes || (o->ent_tbl & 3u) != 0u ||
        o->ent_tbl < o->pool || table_bytes > cfg->pool_bytes || o->ent_tbl - o->pool > cfg->pool_bytes - table_bytes ||
        !cfg->ops->view(o->ent_tbl, table_bytes)) {
        o->reason = AF_MODELS_ERR_POOL;
        return 0;
    }
    return 1;
}

int fx_afm_ipu_resolve(const FxAfModelsConfig *cfg, uint32_t slot, FxAfmIpu *out)
{
    FxAfmIpu o;
    memset(&o, 0, sizeof(o));
    o.reason = AF_MODELS_ERR_POOL;
    if (!cfg || !cfg->ops || !out) return 0;
    if (!pool_and_desc(cfg, &o)) { *out = o; return 0; }
    const FxAfModelsStock *st = fx_afm_stock(cfg, slot);
    if (!st || st->hoff < 0x28u) { o.reason = AF_MODELS_ERR_POOL; *out = o; return 0; }
    const volatile uint8_t *rom = cfg->ops->view(st->rom_va, st->hoff);
    if (!rom || !pcnnp_ok(rom, st->hoff, st->plen)) { o.reason = AF_MODELS_ERR_ROM; *out = o; return 0; }
    const volatile uint8_t *tbl = cfg->ops->view(o.ent_tbl, (uint64_t)o.ent_cnt * cfg->entry_bytes);
    for (uint32_t i = 0u; tbl && i < o.ent_cnt; ++i) {
        const volatile uint8_t *e = tbl + (uint64_t)i * cfg->entry_bytes;
        if (view32(e, cfg->entry_id_off) != st->model_id || view32(e, cfg->entry_sub_off) != 0u) continue;
        const uint32_t rel = view32(e, cfg->entry_rel_off), span = view32(e, cfg->entry_span_off);
        const uint64_t slot_va = o.pool + o.pcnnp_off + rel;
        if ((uint64_t)rel > o.layout_end - o.pcnnp_off || (slot_va & 15u) != 0u ||
            (uint64_t)st->hoff + st->plen > span || (uint64_t)span > o.pool + o.layout_end - slot_va) {
            o.reason = AF_MODELS_ERR_POOL;
            break;
        }
        const volatile uint8_t *slot_hdr = cfg->ops->view(slot_va, st->hoff);
        if (!slot_hdr || !pcnnp_ok(slot_hdr, st->hoff, st->plen)) { o.reason = AF_MODELS_ERR_POOL; break; }
        o.slot_va = slot_va;
        o.slot_span = span;
        o.reason = AF_MODELS_OK;
        o.sig = ipu_sig(&o);
        *out = o;
        return 1;
    }
    o.reason = AF_MODELS_ERR_POOL;
    *out = o;
    return 0;
}
