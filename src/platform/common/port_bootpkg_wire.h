#ifndef FENESTRA_PORT_BOOTPKG_WIRE_H
#define FENESTRA_PORT_BOOTPKG_WIRE_H

#include "port_bootpkg.h"
#include "fenestra_memory.h"
#include "fenestra_module.h"

static inline uint32_t fx_bootpkg_rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline uint64_t fx_bootpkg_rd_u64(const uint8_t *p) {
    return (uint64_t)fx_bootpkg_rd_u32(p) | ((uint64_t)fx_bootpkg_rd_u32(p + 4u) << 32);
}

static inline uint32_t fx_bootpkg_crc32(const uint8_t *data, uint32_t bytes) {
    uint32_t crc = UINT32_C(0xffffffff);
    for (uint32_t i = 0u; i < bytes; ++i) {
        crc ^= data[i];
        for (uint32_t b = 0u; b < 8u; ++b) {
            uint32_t mask = (uint32_t)(-(int32_t)(crc & 1u));
            crc = (crc >> 1) ^ (UINT32_C(0xedb88320) & mask);
        }
    }
    return ~crc;
}

static inline void fx_bootpkg_reset_package(FxBootPkg *p) {
    uint32_t gated = p->static_gates;
    memset(p, 0, sizeof(*p));
    p->fd = -1;
    p->static_gates = gated;
}

static inline uint32_t fx_bootpkg_static_header(const uint8_t *hdr, uint32_t bytes) {
    return (bytes >= 8u && !memcmp(hdr, "FXBPKG02", 8u)) ||
           (bytes >= 12u && fx_bootpkg_rd_u32(hdr + 8u) == 2u);
}

static inline char fx_bootpkg_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static inline int fx_bootpkg_same_file_ci(const char *a, const char *b) {
    if (!a || !b) return 0;
    for (uint32_t i = 0u; i < FX_MODULE_FILE_BYTES; ++i) {
        if (fx_bootpkg_lower(a[i]) != fx_bootpkg_lower(b[i])) return 0;
        if (!a[i]) return 1;
    }
    return 0;
}

static inline int fx_bootpkg_stem_char_ok(char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '_' || c == '-' || c == '.';
}

static inline int fx_bootpkg_parse_stem(const uint8_t raw[FX_BOOTPKG_NAME_BYTES],
                                        char stem[FX_BOOTPKG_NAME_BYTES],
                                        char file[FX_MODULE_FILE_BYTES]) {
    uint32_t len = 0u;
    while (len < FX_BOOTPKG_NAME_BYTES && raw[len]) {
        char c = (char)raw[len];
        if (!fx_bootpkg_stem_char_ok(c)) return 0;
        stem[len++] = c;
    }
    if (!len || len >= FX_BOOTPKG_NAME_BYTES || len + 4u >= FX_MODULE_FILE_BYTES) return 0;
    for (uint32_t i = len; i < FX_BOOTPKG_NAME_BYTES; ++i)
        if (raw[i]) return 0;
    stem[len] = '\0';
    if (!fx_service_name(stem, FX_MODULE_ID_BYTES, 0)) return 0;
    memcpy(file, stem, len);
    memcpy(file + len, ".wlm", 5u);
    return fx_service_name(file, FX_MODULE_FILE_BYTES, 1);
}

static inline FxResult fx_bootpkg_verify_digest(const uint8_t *data, uint32_t size,
                                                const uint8_t expected[32]) {
    uint8_t digest[32];
    fx_sha256(data, size, digest);
    return memcmp(digest, expected, 32u) ? FX_INTEGRITY : FX_OK;
}

static inline FxResult fx_bootpkg_decode_entry(const uint8_t *rec, FxBootPkgEntry *e,
                                               uint32_t data_start, uint32_t total_bytes) {
    if (!fx_bootpkg_parse_stem(rec, e->stem, e->file)) return FX_INTEGRITY;
    e->offset = fx_bootpkg_rd_u32(rec + 32u);
    e->size = fx_bootpkg_rd_u32(rec + 36u);
    e->flags = fx_bootpkg_rd_u32(rec + 40u);
    e->mtime_kind = fx_bootpkg_rd_u32(rec + 44u);
    e->mtime = fx_bootpkg_rd_u64(rec + 48u);
    if (fx_bootpkg_rd_u64(rec + 56u) != 0u) return FX_BOUNDS;
    if (e->size <= FX_MODULE_HEADER || e->size > FX_NATIVE_MODULE_PACKAGE_LIMIT)
        return FX_BOUNDS;
    if (e->offset < data_start || e->offset > total_bytes ||
        e->size > total_bytes - e->offset)
        return FX_BOUNDS;
    memcpy(e->sha256, rec + 64u, 32u);
    return FX_OK;
}

static inline FxResult fx_bootpkg_check_header(const uint8_t *hdr, uint32_t avail_bytes,
                                               const uint8_t identity[32], FxBootPkg *out,
                                               uint32_t *total) {
    if (avail_bytes < FX_BOOTPKG_HEADER_BYTES) return FX_BOUNDS;
    if (memcmp(hdr, out->static_gates ? "FXBPKG02" : "FXBPKG01", 8u) != 0)
        return FX_INTEGRITY;
    uint32_t ver = fx_bootpkg_rd_u32(hdr + 8u);
    uint32_t hbytes = fx_bootpkg_rd_u32(hdr + 12u);
    uint32_t count = fx_bootpkg_rd_u32(hdr + 16u);
    uint32_t ebytes = fx_bootpkg_rd_u32(hdr + 20u);
    uint32_t tbytes = fx_bootpkg_rd_u32(hdr + 24u);
    uint32_t total_bytes = fx_bootpkg_rd_u32(hdr + 28u);
    uint32_t flags = fx_bootpkg_rd_u32(hdr + 32u);
    uint32_t reserved = fx_bootpkg_rd_u32(hdr + 36u);
    if (ver != (out->static_gates ? 2u : 1u) || hbytes != FX_BOOTPKG_HEADER_BYTES ||
        !count || count > FX_BOOTPKG_MAX_ENTRIES || ebytes != FX_BOOTPKG_ENTRY_BYTES ||
        tbytes != count * FX_BOOTPKG_ENTRY_BYTES || reserved != 0u)
        return FX_BOUNDS;
    if (total_bytes < FX_BOOTPKG_HEADER_BYTES + tbytes || total_bytes > FX_BOOTPKG_MAX_BYTES)
        return FX_BOUNDS;
    if (memcmp(hdr + 40u, identity, 32u) != 0) return FX_INTEGRITY;
    out->count = count;
    out->flags = flags;
    out->menu_offset = fx_bootpkg_rd_u32(hdr + 116u);
    out->menu_bytes = fx_bootpkg_rd_u32(hdr + 120u);
    if (out->static_gates) {
        uint32_t asset = fx_bootpkg_rd_u32(hdr + 124u);
        if (flags != (FX_BOOTPKG_FLAG_MENU_CACHE | (asset ? FX_BOOTPKG_FLAG_FONT : 0u)) ||
            fx_bootpkg_rd_u64(hdr + 104u) || fx_bootpkg_rd_u32(hdr + 112u) ||
            out->menu_offset != FX_BOOTPKG_HEADER_BYTES + tbytes ||
            out->menu_bytes != FX_BOOTPKG_MENU_HEADER_BYTES + count * FX_BOOTPKG_MENU_ROW_BYTES ||
            (asset && asset < 52u) || asset > total_bytes)
            return FX_BOUNDS;
        out->directory_bytes = out->menu_offset + out->menu_bytes + (asset ? 32u : 0u);
        out->asset_bytes = asset;
        out->asset_offset = total_bytes - asset;
        if (out->directory_bytes + count * (FX_MODULE_HEADER + 4u) > out->asset_offset)
            return FX_BOUNDS;
    }
    memcpy(out->header, hdr, FX_BOOTPKG_HEADER_BYTES);
    memcpy(out->identity, identity, 32u);
    *total = total_bytes;
    return FX_OK;
}

static inline int fx_bootpkg_menu_identifier(const uint8_t *p, int dotted) {
    if (!fx_bootpkg_stem_char_ok((char)*p) || *p == '-' || *p == '_' || *p == '.') return 0;
    uint32_t i = 1u;
    while (i < 32u && p[i]) {
        if (!fx_bootpkg_stem_char_ok((char)p[i]) || (!dotted && p[i] == '.')) return 0;
        ++i;
    }
    if (i == 32u) return 0;
    for (; i < 32u; ++i)
        if (p[i]) return 0;
    return 1;
}

static inline int fx_bootpkg_menu_text(const uint8_t *p, uint32_t units, uint32_t limit, int req) {
    int high = 0, ended = 0, visible = 0;
    for (uint32_t i = 0u; i < units; ++i, p += 2u) {
        uint32_t c = (uint32_t)p[0] | ((uint32_t)p[1] << 8);
        if (high != (c >= 0xdc00u && c <= 0xdfffu)) return 0;
        high = (c >= 0xd800u && c <= 0xdbffu);
        if (!c) { ended = 1; continue; }
        if (ended || i >= limit || c < 32u) return 0;
        if (c != ' ') visible = 1;
    }
    return ended && (!req || visible);
}

static inline int fx_bootpkg_row_matches(const FxBootPkg *p, uint32_t i) {
    return p->menu_rows &&
           !memcmp(p->menu_rows + i * FX_BOOTPKG_MENU_ROW_BYTES, p->entries[i].stem, 16u);
}

static inline int fx_bootpkg_valid_row(const uint8_t *row, const FxBootPkgEntry *entry) {
    uint32_t place = fx_bootpkg_rd_u32(row + 80u);
    uint32_t flags = fx_bootpkg_rd_u32(row + 88u);
    uint32_t trig = fx_bootpkg_rd_u32(row + FX_BOOTPKG_TRIGGER_OFFSET);
    if (!((place >= 1u && place <= 4u) || place == 18u || place == 19u) ||
        (flags != 1u && flags != 3u) || trig > FX_BOOTPKG_TRIGGER_MAX)
        return 0;
    if (entry->stem[8] || memcmp(row, entry->stem, 16u) != 0 ||
        !fx_bootpkg_menu_identifier((const uint8_t *)entry->stem, 0) ||
        !fx_bootpkg_menu_identifier(row + 16u, 1) ||
        !fx_bootpkg_menu_identifier(row + 48u, 0))
        return 0;
    return fx_bootpkg_menu_text(row + 92u, 24u, 23u, 1) &&
           fx_bootpkg_menu_text(row + 140u, 24u, 23u, 1) &&
           fx_bootpkg_menu_text(row + 188u, 48u, 47u, 0) &&
           fx_bootpkg_menu_text(row + 284u, 48u, 47u, 0);
}

static inline FxResult fx_bootpkg_check_menu(const uint8_t *menu, FxBootPkg *p) {
    const uint8_t *rows = menu + FX_BOOTPKG_MENU_HEADER_BYTES;
    if (memcmp(menu, "FXMC02\0", 8u) != 0 || fx_bootpkg_rd_u32(menu + 8u) != 2u ||
        fx_bootpkg_rd_u32(menu + 12u) != p->count || fx_bootpkg_rd_u32(menu + 16u) != 0u ||
        fx_bootpkg_crc32(rows, p->count * FX_BOOTPKG_MENU_ROW_BYTES) !=
            fx_bootpkg_rd_u32(menu + 20u))
        return FX_INTEGRITY;
    for (uint32_t i = 0u; i < p->count; ++i) {
        const uint8_t *row = rows + i * FX_BOOTPKG_MENU_ROW_BYTES;
        if (!fx_bootpkg_valid_row(row, &p->entries[i])) return FX_INTEGRITY;
        for (const uint8_t *prev = rows; prev < row; prev += FX_BOOTPKG_MENU_ROW_BYTES)
            if (!memcmp(prev + 16u, row + 16u, 32u) || !memcmp(prev + 48u, row + 48u, 32u))
                return FX_INTEGRITY;
    }
    p->menu_rows = rows;
    return FX_OK;
}

#endif
