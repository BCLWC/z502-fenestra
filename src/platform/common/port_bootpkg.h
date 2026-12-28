#ifndef FENESTRA_PORT_BOOTPKG_H
#define FENESTRA_PORT_BOOTPKG_H

#include "fenestra.h"
#include "fenestra_text.h"
#include "fenestra_services.h"
#include "fenestra_file_observer.h"
#include "fenestra_module_index.h"

#define FX_BOOTPKG_HEADER_BYTES 128u
#define FX_BOOTPKG_ENTRY_BYTES  128u
#define FX_BOOTPKG_NAME_BYTES   32u
#define FX_BOOTPKG_MAX_ENTRIES  64u
#define FX_BOOTPKG_MAX_BYTES    (4u * 1024u * 1024u)

typedef struct {
    char stem[FX_BOOTPKG_NAME_BYTES];
    char file[FX_MODULE_FILE_BYTES];
    uint32_t offset;
    uint32_t size;
    uint8_t sha256[32];
} FxBootPkgEntry;

typedef struct {
    void *raw_alloc;
    uint8_t *raw;
    uint32_t raw_bytes;
    uint32_t count;
    uint32_t cursor;
    FxBootPkgEntry entries[FX_BOOTPKG_MAX_ENTRIES];
} FxBootPkg;

typedef struct {
    const uint8_t *data;
    uint32_t size;
    uint32_t pos;
    int opened;
} FxBootPkgStageCtx;

FxResult fx_port_bootpkg_load(FxBootPkg *out, const uint8_t identity[32],
                              FxFileObserver observer);
void fx_port_bootpkg_activate(const FxBootPkg *pkg);
void fx_port_bootpkg_release(FxBootPkg *pkg);

void fx_port_bootpkg_dir_io(FxBootPkg *pkg, FxModuleDirectory *io);
FxResult fx_port_bootpkg_preflight(const FxBootPkg *pkg, FxDiscoveredModule *entry,
                                   const uint8_t firmware[32], uint64_t capabilities);
int fx_port_bootpkg_stage_files(const char *module_path, uint32_t bytes,
                                FxTextFiles *files, FxBootPkgStageCtx *ctx);

#endif
