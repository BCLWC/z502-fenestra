"""The budget of a module: its own time, not the time that it waits while the camera has the processor."""
from __future__ import annotations

import re
import subprocess
import tempfile
import unittest
from pathlib import Path

from host import toolchain

ROOT = Path(__file__).resolve().parents[1]
HARNESS = r'''
#include "fenestra_services.h"
#include "fenestra_memory.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>
enum { READY = 2, FAILED = 3, KHZ = 24000 };
typedef struct { uint64_t continuation[36], interrupted_at; uint32_t trap_anchor; struct { uint32_t faults, error; } diagnostics; } FxPortExecContext;
typedef struct { uint32_t generation, phase; } Runtime;
typedef struct FxPortModuleSession {
    FxPortExecContext exec;
    struct { struct { Runtime runtime; struct { uint32_t entry_offset; } module; } loader; } stage;
    struct { uint32_t user_stack_bytes; } layout;
    uint32_t arena, lease, phase, operation, busy, closed;
    uint64_t deadline, spent, allowed, from;
    uint8_t *api, *image, *user_stack;
    uintptr_t private_root, user_root;
    int module_result;
} FxPortModuleSession;

static uint64_t time_, needs, slice, away;      /* ticks: now; the module's work; until an interrupt; until it goes on */
static uint32_t entries;
static uint64_t now(void) { return time_ / KHZ; }
static uint64_t ticks(void) { return time_; }
static uint64_t ticks_of(uint32_t ms) { return (uint64_t)ms * KHZ; }
static int worker_stack(const FxPortModuleSession *s) { (void)s; return 1; }
static FxResult fail(FxPortModuleSession *s, FxResult e) { s->closed = 1; s->phase = FAILED; return e; }
#define fx_exec_live(a) ((void)(a), FX_OK)
#define fx_heartbeat(r, c) ((void)(r), (void)(c), FX_OK)
#define fx_execution_resume(r, c) ((void)(r), (void)(c), FX_OK)
#define fx_execution_idle(r, c) ((void)(r), (void)(c), FX_OK)
#define fx_acquire(r, g, c, l) ((void)(r), (void)(g), (void)(c), *(l) = 1u, FX_OK)
#define fx_release(r, l, c) ((void)(r), (void)(l), (void)(c), FX_OK)
/* 0: it has come to its end. Else an interrupt, which leaves the call from inside: nothing after it is run */
static int interrupted;
static int fx_port_user_call(uintptr_t entry, void *api, uintptr_t root, uintptr_t stack, FxPortExecContext *e) {
    (void)entry; (void)api; (void)root; (void)stack;
    ++entries;
    const uint64_t n = needs < slice ? needs : slice;
    time_ += n;
    needs -= n;
    interrupted = needs != 0;
    e->continuation[34] = needs != 0;
    e->interrupted_at = time_;
    return 7;
}
static int operation(FxPortExecContext *context);
static FxResult fx_port_exec_call(FxPortExecContext *e, uintptr_t root, int (*op)(FxPortExecContext *)) {
    (void)root;
    const uint64_t spent = ((FxPortModuleSession *)e)->spent;
    interrupted = 0;
    const FxResult r = (FxResult)op(e);
    if (interrupted) {
        assert(((FxPortModuleSession *)e)->spent == spent);
        time_ += away;                          /* the camera's tasks, before the caller goes on */
        return FX_INTERRUPTED;
    }
    return r;
}
@CODE@
static FxPortModuleSession s;
static FxModuleServices api;
/* one call of the module; how long it took in ms, or 0 when it was ended */
static uint32_t call(uint32_t budget, uint64_t work_ms, uint64_t slice_ms, uint64_t away_ms) {
    int result = 0;
    const uint64_t from = time_;
    s = (FxPortModuleSession){.phase = READY, .api = (uint8_t *)&api};
    needs = work_ms * KHZ; slice = slice_ms * KHZ; away = away_ms * KHZ;
    entries = 0;
    for (;;) {
        const FxResult r = session_invoke_ex(&s, budget, 0, 0, &result);
        if (r == FX_OK) { assert(result == 7 && !s.exec.continuation[34]); return (uint32_t)((time_ - from) / KHZ); }
        if (r == FX_TIMEOUT) { assert(s.phase == FAILED); return 0; }
        assert(r == FX_INTERRUPTED && s.phase == READY && entries < 100000);
    }
}
int main(void) {
    api.abi = FX_ABI; api.bytes = sizeof(api);
    time_ = UINT64_C(5000) * KHZ;
    assert(call(1000, 5, 1000, 0) == 5);
    /* little to do and the camera is busy, for much longer than the budget: at once, or again and again */
    assert(call(1000, 5, 1, 2500) == 4 * 2500 + 5);
    assert(call(100, 5, 1, 60000) == 4 * 60000 + 5);
    assert(call(100, 90, 1, 30) == 89 * 30 + 90);
    /* it hangs: ended after its budget, with an idle camera and with a busy one */
    const uint64_t from = time_;
    assert(!call(1000, 1000000, 10, 0) && time_ - from <= UINT64_C(1010) * KHZ && time_ - from >= UINT64_C(1000) * KHZ);
    assert(!call(1000, 1000000, 10, 90) && entries == 100);
    /* each call has all of the budget */
    for (int i = 0; i < 50; ++i) assert(call(100, 60, 10, 0) == 60);
    /* the last calls before a stop end at a time of day, whatever the module does meanwhile */
    int result = 0;
    s = (FxPortModuleSession){.phase = READY, .api = (uint8_t *)&api};
    needs = UINT64_C(1000000) * KHZ; slice = KHZ; away = 40 * KHZ;
    assert(session_invoke_ex(&s, 1000, 0, 0, &result) == FX_INTERRUPTED);
    const uint64_t end = now() + 200;
    FxResult r;
    while ((r = session_invoke_ex(&s, 0, end, 1, &result)) == FX_INTERRUPTED) assert(now() < end + 50);
    assert(r == FX_TIMEOUT && now() >= end);
    return 0;
}
'''


class PortModuleBudgetTests(unittest.TestCase):
    def test_only_the_time_of_the_module_counts(self) -> None:
        cc = toolchain.resolve_host_cc()
        if not cc:
            self.skipTest('C compiler required')
        text = (ROOT / 'src/platform/common/port_module_session.c').read_text(encoding='utf-8')
        parts = [re.search(rf'static {name}\(.*?\n\}}', text, re.S) for name in ('int operation', 'FxResult session_invoke_ex')]
        self.assertTrue(all(parts))
        body, cut = re.subn(r'\n    if\(s->operation==0u\) \{.*?\n    \}', '', parts[0].group(0), flags=re.S)     # the start of the module
        self.assertEqual(cut, 1)
        # an interrupt does not come back to operation(): what follows the call there is not run, here by this line
        self.assertEqual(body.count('if(s->exec.continuation[34])return FX_INTERRUPTED;'), 1)
        code = HARNESS.replace('@CODE@', body + '\n' + parts[1].group(0))
        with tempfile.TemporaryDirectory() as td:
            exe, source = Path(td) / 'budget', Path(td) / 'budget.c'
            source.write_text(code, encoding='utf-8')
            subprocess.run([cc, '-std=c11', '-O1', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-Iinclude', '-Isrc',
                            source, 'src/memory.c', '-o', exe], cwd=ROOT, env=toolchain.host_compile_env(), check=True, timeout=60)
            subprocess.run([exe], check=True, timeout=60)


if __name__ == '__main__':
    unittest.main()
