#ifndef FENESTRA_PORT_BOOTPKG_H
#define FENESTRA_PORT_BOOTPKG_H

#include "fenestra.h"
#include "fenestra_text.h"
#include "fenestra_services.h"
#include "fenestra_file_observer.h"
#include "fenestra_module_index.h"

#define FX_BOOTPKG_HEADER_BYTES      128u
#define FX_BOOTPKG_ENTRY_BYTES       128u
#define FX_BOOTPKG_NAME_BYTES        32u
#define FX_BOOTPKG_MAX_ENTRIES       64u
#define FX_BOOTPKG_MAX_BYTES         (4u * 1024u * 1024u)
#define FX_BOOTPKG_FLAG_MENU_CACHE   4u
#define FX_BOOTPKG_FLAG_FONT         8u
#define FX_BOOTPKG_MENU_HEADER_BYTES 24u
#define FX_BOOTPKG_MENU_ROW_BYTES    384u
#define FX_BOOTPKG_TRIGGER_OFFSET    380u
#define FX_BOOTPKG_TRIGGER_BOOT      0u
#define FX_BOOTPKG_TRIGGER_ON_DEMAND 1u
#define FX_BOOTPKG_TRIGGER_MAX       5u

typedef struct {
    char stem[FX_BOOTPKG_NAME_BYTES];
    char file[FX_MODULE_FILE_BYTES];
    uint32_t offset;
    uint32_t size;
    uint32_t flags;
    uint32_t mtime_kind;
    uint64_t mtime;
    uint8_t sha256[32];
} FxBootPkgEntry;

typedef struct {
    void *raw_alloc;
    uint8_t *raw;
    uint32_t raw_bytes;
    uint32_t raw_offset;
    uint32_t window;
    void *directory_alloc;
    uint8_t *directory;
    uint32_t directory_bytes;
    uint32_t menu_offset;
    uint32_t menu_bytes;
    uint32_t asset_bytes;
    uint32_t asset_offset;
    uint32_t static_gates;
    uint32_t flags;
    uint32_t count;
    uint32_t cursor;
    int32_t fd;
    uint64_t launch;
    FxFileObserver observer;
    FxCapacityClaim claim;
    const uint8_t *menu_rows;
    uint8_t header[FX_BOOTPKG_HEADER_BYTES];
    uint8_t identity[32];
    FxBootPkgEntry entries[FX_BOOTPKG_MAX_ENTRIES];
} FxBootPkg;

typedef struct {
    const uint8_t *data;
    uint32_t size;
    uint32_t pos;
    int opened;
} FxBootPkgStageCtx;

FxResult fx_port_bootpkg_parse(const uint8_t *raw, uint32_t raw_bytes,
                               const uint8_t identity[32], FxBootPkg *out);
const uint8_t *fx_port_bootpkg_entry_data(const FxBootPkg *pkg, uint32_t index,
                                          uint32_t *size_out);

FxResult fx_port_bootpkg_load(FxBootPkg *out, const uint8_t identity[32],
                              FxFileObserver observer);
FxResult fx_port_bootpkg_reopen(FxBootPkg *out, const uint8_t identity[32],
                                FxFileObserver observer,
                                const uint8_t expected[FX_BOOTPKG_HEADER_BYTES]);
FxResult fx_port_bootpkg_advance(FxBootPkg *pkg, uint32_t index);
FxResult fx_port_bootpkg_finish(FxBootPkg *pkg);
void fx_port_bootpkg_activate(const FxBootPkg *pkg);
void fx_port_bootpkg_release(FxBootPkg *pkg);

void fx_port_bootpkg_dir_io(FxBootPkg *pkg, FxModuleDirectory *io);
FxResult fx_port_bootpkg_preflight(const FxBootPkg *pkg, FxDiscoveredModule *entry,
                                   const uint8_t firmware[32], uint64_t capabilities);
FxResult fx_port_bootpkg_preflight_index(const FxBootPkg *pkg, uint32_t index,
                                         const uint8_t firmware[32], uint64_t capabilities,
                                         FxDiscoveredModule *out);
int fx_port_bootpkg_stage_files(const char *module_path, uint32_t bytes,
                                FxTextFiles *files, FxBootPkgStageCtx *ctx);

#endif
