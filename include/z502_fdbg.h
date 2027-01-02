#ifndef FENESTRA_Z502_FDBG_H
#define FENESTRA_Z502_FDBG_H
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>

#define FX_Z502_PTP_FDBG             10u
#define FX_Z502_FDBG_VERSION         2u
#define FX_Z502_FDBG_HEADER          32u
#define FX_Z502_PTP_EXT_PAYLOAD      16384u
#define FX_Z502_FDBG_MAX_CHUNK       12288u
#define FX_Z502_FDBG_MAX_FILE_BYTES  (16u * 1024u * 1024u)
#define FX_Z502_FDBG_DIR_RECORD      64u
#define FX_Z502_FDBG_CAVE_RECORD     64u
#define FX_Z502_FDBG_PATH_MAX        96u
#define FX_Z502_FDBG_NAME_MAX        48u

enum {
    FX_Z502_FDBG_STATUS          = 1u,
    FX_Z502_FDBG_POOL_STAT       = 2u,
    FX_Z502_FDBG_CAVE_PROBE      = 3u,
    FX_Z502_FDBG_CAVE_STAT       = 4u,
    FX_Z502_FDBG_WRITE_MEMORY    = 9u,
    FX_Z502_FDBG_FS_LIST         = 20u,
    FX_Z502_FDBG_FS_READ_BEGIN   = 21u,
    FX_Z502_FDBG_FS_READ_CHUNK   = 22u,
    FX_Z502_FDBG_FS_READ_END     = 23u,
    FX_Z502_FDBG_FS_WRITE_BEGIN  = 24u,
    FX_Z502_FDBG_FS_WRITE_CHUNK  = 25u,
    FX_Z502_FDBG_FS_WRITE_COMMIT = 26u,
    FX_Z502_FDBG_FS_WRITE_ABORT  = 27u,
    FX_Z502_FDBG_FS_DELETE       = 28u,
    FX_Z502_FDBG_HOT_RELOAD      = 30u,
    FX_Z502_FDBG_HOT_STATUS      = 31u,
    FX_Z502_FDBG_HOT_LIST        = 32u,
    FX_Z502_FDBG_HOT_UNLOAD      = 33u,
};

enum {
    FX_Z502_FDBG_OK              = 0u,
    FX_Z502_FDBG_ERR_DENIED      = 1u,
    FX_Z502_FDBG_ERR_ARGUMENT    = 2u,
    FX_Z502_FDBG_ERR_PATH        = 3u,
    FX_Z502_FDBG_ERR_STATE       = 4u,
    FX_Z502_FDBG_ERR_IO          = 5u,
    FX_Z502_FDBG_ERR_CRC         = 6u,
    FX_Z502_FDBG_ERR_LIMIT       = 7u,
    FX_Z502_FDBG_ERR_NOT_FOUND   = 8u,
    FX_Z502_FDBG_ERR_UNSUPPORTED = 9u,
};

enum {
    FX_Z502_FDBG_FLAG_DEV_MODE     = 1u << 0,
    FX_Z502_FDBG_FLAG_CARD_MOUNTED = 1u << 1,
    FX_Z502_FDBG_FLAG_EXT_BUFFERS  = 1u << 2,
    FX_Z502_FDBG_FLAG_READ_ACTIVE  = 1u << 3,
    FX_Z502_FDBG_FLAG_WRITE_ACTIVE = 1u << 4,
};

typedef struct {
    uint32_t ext_oom, ext_attached;
    _Atomic uint32_t abort_req;
    uint64_t last_session;
    uint32_t last_generation;
    uint32_t rd_active;
    int32_t rd_fd;
    uint32_t rd_offset, rd_crc;
    uint32_t wr_active;
    int32_t wr_fd;
    uint32_t wr_expected, wr_written, wr_expected_crc, wr_crc;
    char wr_target[FX_Z502_FDBG_PATH_MAX];
    char wr_tmp[FX_Z502_FDBG_PATH_MAX];
    uint32_t ops_ok, ops_denied, bytes_read, bytes_written;
} Z502FdbgState;

typedef struct {
    int32_t (*open)(void *ctx, const char *path, uint32_t flags, uint32_t attr);
    uint32_t (*read)(void *ctx, int32_t fd, void *dst, uint32_t bytes, uint32_t *done);
    uint32_t (*write)(void *ctx, int32_t fd, const void *src, uint32_t bytes, uint32_t *done);
    uint32_t (*close)(void *ctx, int32_t fd);
    uint32_t (*unlink)(void *ctx, const char *path);
    uint32_t (*rename)(void *ctx, const char *old_path, const char *new_path);
    uint32_t (*dir_open)(void *ctx, const char *path, int32_t *fd);
    /* Returns 0=entry, 1=eof, 2=io error. */
    uint32_t (*dir_next)(void *ctx, int32_t fd, char name_out[FX_Z502_FDBG_NAME_MAX],
                         uint64_t *size_out, uint32_t *attr_out);
    uint32_t (*dir_close)(void *ctx, int32_t fd);
    char (*active_drive)(void *ctx);
    int (*dev_mode_on)(void *ctx);
    int (*card_mounted)(void *ctx);
    uint32_t (*payload_limit)(void *ctx);
    uint32_t (*hot_request)(void *ctx, uint32_t mode, const char *target_name);
    void (*hot_status)(void *ctx, uint32_t *state, uint32_t *result,
                       uint32_t *updated, uint32_t *failed, uint32_t *skipped);
    uint32_t (*hot_list)(void *ctx, uint32_t offset, uint8_t *out, uint32_t out_cap,
                         uint32_t *out_count, uint32_t *has_more);
    uint32_t (*mkdir)(void *ctx, const char *path);
    void (*pool_stat)(void *ctx, uint32_t out[8]);
    uint32_t (*cave_probe)(void *ctx, uint8_t *out, uint32_t out_cap, uint32_t *out_count);
    void (*cave_stat)(void *ctx, uint32_t out[8]);
} Z502FdbgIO;

void z502_fdbg_init(Z502FdbgState *st);
void z502_fdbg_request_abort(Z502FdbgState *st);
void z502_fdbg_abort_all(Z502FdbgState *st, const Z502FdbgIO *io, void *ctx);
void z502_fdbg_tick(Z502FdbgState *st, const Z502FdbgIO *io, void *ctx,
                    uint64_t session, uint32_t generation, int enabled);
uint32_t z502_fdbg_handle(Z502FdbgState *st, const Z502FdbgIO *io, void *ctx,
                          const uint8_t *in, uint32_t bytes,
                          uint8_t *out, uint32_t out_cap, uint32_t *out_bytes);

#endif
