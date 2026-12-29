/* "camera.motion.gyro" version 1: ICM-42605 200 Hz gyroscope capture and non-destructive
 * GyroflowProtobuf v1 (.MOV/.MP4) embedding / .gcsv sidecar logging on Nikon Z50II.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0, with the Fenestra commercial photography permission (EXCEPTIONS.md).
 *
 * - Default OFF on boot; lazy DMA-aligned context (~21 KB) is allocated only when enabled and
 *   guarded by PORT_MEMORY_RESERVE / PORT_MEMORY_RESERVE_PIECE.
 * - Saves and restores stock ICM-42605 PWR_MGMT0 (0x4E) and GYRO_CONFIG0 (0x4F) on stop,
 *   detach, panic, and shutdown.
 * - Post-stop .MOV/.MP4 embedding runs incrementally across service ticks (non-blocking) and
 *   appends a GyroflowProtobuf v1 mdat + second top-level meta/gpmd moov strictly after EOF.
 *
 * All messages are little endian; reserved fields must be zero. */
#ifndef PORT_GYRO_H
#define PORT_GYRO_H
#include <stdint.h>

#define FX_Z502_GYRO_BINDING "camera.motion.gyro"
#define FX_Z502_GYRO_VERSION 1u

enum {
    FX_Z502_GYRO_OP_QUERY      = 0u, /* no data. Reply: FxZ502GyroStatus */
    FX_Z502_GYRO_OP_CONFIG_SET = 1u, /* FxZ502GyroConfig. Reply: FxZ502GyroStatus */
    FX_Z502_GYRO_OP_CLEAR      = 2u  /* no data. Disables gyro & restores IMU; reply: empty */
};

enum {
    FX_Z502_GYRO_OFF   = 0u,
    FX_Z502_GYRO_EMBED = 1u, /* non-destructive GyroflowProtobuf track in .MOV/.MP4 */
    FX_Z502_GYRO_GCSV  = 2u, /* Gyroflow 1.3 .gcsv sidecar file */
    FX_Z502_GYRO_BOTH  = 3u  /* both embedded track and .gcsv sidecar */
};

enum {
    FX_Z502_GYRO_ORIENT_XYZ = 0u,
    FX_Z502_GYRO_ORIENT_xYZ = 1u,
    FX_Z502_GYRO_ORIENT_XyZ = 2u,
    FX_Z502_GYRO_ORIENT_XYz = 3u,
    FX_Z502_GYRO_ORIENT_YxZ = 4u,
    FX_Z502_GYRO_ORIENT_yXZ = 5u,
    FX_Z502_GYRO_ORIENT_YXz = 6u,
    FX_Z502_GYRO_ORIENT_yxZ = 7u,
    FX_Z502_GYRO_ORIENT_COUNT = 8u
};

enum {
    FX_Z502_GYRO_ST_IDLE      = 0u,
    FX_Z502_GYRO_ST_ARMED     = 1u,
    FX_Z502_GYRO_ST_RECORDING = 2u,
    FX_Z502_GYRO_ST_STOPPING  = 3u,
    FX_Z502_GYRO_ST_WAIT_MOV  = 4u,
    FX_Z502_GYRO_ST_EMBEDDING = 5u
};

typedef struct {
    uint32_t mode;        /* FX_Z502_GYRO_OFF..BOTH */
    uint32_t orientation; /* FX_Z502_GYRO_ORIENT_XYZ..yxZ */
    uint32_t reserved[2]; /* must be 0 */
} FxZ502GyroConfig;
_Static_assert(sizeof(FxZ502GyroConfig) == 16u, "Z50II gyro config ABI");

typedef struct {
    uint32_t ready;           /* 1 if all 4 routes & firmware words verified */
    uint32_t chip_ok;         /* 1 if ICM-42605 detected (IMU_IS_ICM == 1) */
    uint32_t mode;            /* active mode (0..3) */
    uint32_t orientation;     /* active orientation preset (0..7) */
    uint32_t state;           /* FX_Z502_GYRO_ST_* */
    uint32_t clips_embedded;  /* successful embedded clips this session */
    uint32_t last_embed_ok;   /* 1 if last finished embed succeeded */
    uint32_t samples_written; /* samples written for current/last clip */
    uint32_t dropped;         /* ring-buffer drops for current/last clip */
    uint32_t desyncs;         /* FIFO header desync recoveries */
    int32_t  bias_mdps[3];    /* last clip zero-drift bias in milli-deg/s */
    uint32_t intf_cfg0;       /* live ICM-42605 INTF_CONFIG0 register value */
} FxZ502GyroStatus;
_Static_assert(sizeof(FxZ502GyroStatus) == 56u, "Z50II gyro status ABI");

#endif
