/* Data rate of the camera's own movie formats: "camera.video.quality" version 2 and "camera.video.prores" version 1.
 * SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0, with the Fenestra commercial photography permission (EXCEPTIONS.md).
 *
 * Both start as stock and go back to stock when the plugin stops, faults or closes the binding. Nothing changes
 * while a recording runs: a change is refused with FX_BUSY then, and one that has to go back does so after it.
 *
 * H.265: the messages are in h265_quality_record.h (STATUS, SET, CLEAR; every reply is an RwhqStatus). */
#ifndef PORT_VIDEO_RATES_H
#define PORT_VIDEO_RATES_H
#include <stdint.h>
#include "h265_quality_record.h"

#define H265_RATE_NAME "camera.video.quality"
#define H265_RATE_VERSION 2u

/* Nikon Z50II C 1.03 bidirectional H.265 bitrate policy bounds.
 * Hardware encoder & buffer sizer enforce HEVC Level 6.1 (table bps <= 480 Mbps,
 * encoder target = table * 5/6 <= 400 Mbps). */
#define FX_Z502_H265_FORMATS \
    (RWHQ_FORMAT_BIT(RWHQ_SIZE_3840, 0u) | RWHQ_FORMAT_BIT(RWHQ_SIZE_3840, 1u) | \
     RWHQ_FORMAT_BIT(RWHQ_SIZE_1920, 0u) | RWHQ_FORMAT_BIT(RWHQ_SIZE_1920, 1u))
#define FX_Z502_H265_PERCENT_MIN 50u
#define FX_Z502_H265_PERCENT_MAX 200u
#define FX_Z502_H265_MAX_TABLE_BPS 480000000u
#define FX_Z502_H265_MIN_TABLE_BPS 10000000u

#define PRORES_GRADE_NAME "camera.video.prores"
#define PRORES_GRADE_VERSION 1u
enum {
    PRORES_GRADE_STATUS = 0u,       /* no data. Reply: ProresGradeStatus */
    PRORES_GRADE_SET                /* ProresGradeSet. Reply: ProresGradeStatus with the new state.
                                       FX_ARGUMENT: bad grade or policy; FX_BUSY: a recording runs;
                                       FX_CAPABILITY, FX_INTEGRITY, FX_STATE: `reason` stays with the same number */
};
#define PRORES_GRADE_POLICY_BYTES 192u  /* RwprPolicyRecord version 3: what each grade is */
typedef struct {
    uint32_t grade;                 /* 0 HQ (the camera's own), 1 422, 2 LT, 3 Proxy */
    uint32_t reserved;
    uint8_t policy[PRORES_GRADE_POLICY_BYTES];
} ProresGradeSet;
typedef struct {
    uint32_t grade;                 /* what the next ProRes 422 recording will use */
    uint32_t ready;                 /* 1: a grade other than HQ can be used */
    uint32_t active;                /* 1: `grade` is not HQ and will be used */
    uint32_t reason;                /* the last FxResult that kept it from working, 0 none */
    uint32_t recording;             /* 0 idle, 1 being prepared, 2 recording, 3 finishing; any movie format */
    uint32_t recordings;            /* number of the recording that runs now, 0 none */
} ProresGradeStatus;
_Static_assert(sizeof(ProresGradeSet) == 200u && sizeof(ProresGradeStatus) == 24u, "camera.video.prores v1");
#endif
