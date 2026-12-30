"""The smaller number of tables a camera may give to each module (FX_PORT_SESSION_POOL)."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]

SOURCE = r"""
#include <assert.h>
#include <stdio.h>
#include "fenestra_exec.h"
#include "fenestra_core_port.h"
#include "port_worker.h"

static FxImageBounds bounds;
void fx_core_image_bounds(FxImageBounds *out) { *out = bounds; }

/* how many tables a view needs that holds the images and a session of so many bytes at this place */
static uint32_t needed(uintptr_t at, uint32_t bytes)
{
    uint32_t n = 1u;
    for (unsigned shift = 30u; shift > 12u; shift -= 9u) {
        const uintptr_t from[3] = {bounds.core_rx_begin >> shift, bounds.port_rx_begin >> shift, at >> shift};
        const uintptr_t to[3] = {(bounds.core_rw_end - 1u) >> shift, (bounds.port_rw_end - 1u) >> shift, (at + bytes - 1u) >> shift};
        for (unsigned i = 0u; i < 3u; ++i)
            for (uintptr_t v = from[i]; v <= to[i]; ++v) {
                int before = 0;
                for (unsigned k = 0u; k < i; ++k) before |= v >= from[k] && v <= to[k];
                n += !before;
            }
    }
    return n;
}
static void place(uintptr_t core, uint32_t core_bytes, uintptr_t port, uint32_t port_bytes)
{
    bounds = (FxImageBounds){core, core + 4096u, core + 4096u, core + core_bytes, port, port + 4096u, port + 4096u, port + port_bytes};
}
static uint32_t check(FxModuleStacks stacks)
{
    uint32_t most = 0u;
    for (uint32_t image = 4096u; image <= 5u * 1048576u; image += 61440u) {
        FxExecLayout full = {0}, small = {0};
        assert(fx_exec_layout_stacks(20480u, 65536u, image, 32768u, 0u, stacks, &full) == FX_OK);
        assert(fx_port_session_layout_stacks(65536u, image, stacks, &small) == FX_OK);
        assert(small.tables <= full.tables);
        /* every part in its place, none over the next one */
        assert(small.user_tables == small.private_tables + small.tables * 4096u);
        assert(small.native_stack == small.user_tables + small.tables * 4096u + 4096u);
        assert(small.api == small.native_stack + small.native_stack_bytes);
        assert(small.exchange == small.api + 4096u);
        assert(small.user_stack > small.extra && small.expected == small.user_stack + small.user_stack_bytes + 4096u);
        assert(small.staging == small.expected + small.image_bytes / 4096u * 8u);
        assert(small.image >= small.staging + small.image_bytes / 4096u * 8u && !(small.image & 4095u));
        assert(small.bytes == small.image + small.image_bytes);
        assert(small.native_stack_bytes == stacks.native_bytes && small.user_stack_bytes == stacks.user_bytes);
        /* enough at every place the pool can give */
        for (uintptr_t at = FX_PORT_SESSION_POOL; at + small.bytes <= FX_PORT_SESSION_POOL + FX_PORT_SESSION_POOL_BYTES; at += 4096u)
            assert(needed(at, small.bytes) <= small.tables);
        if (image < 1048576u && small.tables > most) most = small.tables;
    }
    return most;
}

int main(void)
{
    const FxModuleStacks usual = {65536u, 65536u}, less = {32768u, 16384u};
    FxExecLayout before = {0};
    assert(fx_port_session_layout_stacks(65536u, 4096u, usual, &before) == FX_OK && before.tables == 27u);   /* no images known */
    place(0xa17040000u, 0x60000u, 0xa17284000u, 0xbb000u);      /* where the camera has them */
    assert(check(usual) == 7u && check(less) == 7u);
    place(0xa17040000u, 0x60000u, 0xa17380000u, 0xbb000u);      /* the Port over a border of 2 MiB */
    assert(check(less) == 8u);
    place(0xa170a0000u, 0x60000u, 0xa17110000u, 0xbb000u);      /* both in one piece */
    assert(check(less) == 6u);
    place(0xa3ffff000u, 0x60000u, 0xa80000000u, 0xbb000u);      /* far from the pool, over a border of 1 GiB */
    assert(check(less) >= 9u);
    puts("ok");
    return 0;
}
"""


class PortSessionTablesTests(unittest.TestCase):
    @unittest.skipIf(sys.platform == 'win32', 'the linker must drop unused functions')
    def test_parts_follow_each_other_with_fewer_tables(self) -> None:
        cc = shutil.which('clang') or shutil.which('cc')
        if not cc:
            self.skipTest('C compiler required')
        # Only the two layout functions of the session are needed.
        text = (ROOT / 'src/platform/common/port_module_session.c').read_text(encoding='utf-8')
        begin = text.index('#ifdef FX_PORT_SESSION_POOL')
        part = text[begin:text.index('FxResult fx_port_session_init(', begin)]
        part = part.replace('(uint32_t)sizeof(FxPortModuleSession)', '20480u').replace('EXCHANGE', '32768u')
        part = part.replace('if(package>PACKAGE || image>IMAGE)return FX_BOUNDS;', '')
        strip = '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections'
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = Path(tmp) / 't.c', Path(tmp) / 't'
            src.write_text(SOURCE.replace('/* how many tables', part + '\n/* how many tables'), encoding='utf-8')
            subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-DFX_PORT_SESSION_POOL=UINT64_C(0xa1702b000)', '-DFX_PORT_SESSION_POOL_BYTES=(15u<<20)',
                            '-DFX_EXEC_UNIT_TEST=1', '-fsanitize=undefined', '-ffunction-sections', strip,
                            '-I', str(ROOT / 'include'), '-I', str(ROOT / 'src'), '-I', str(ROOT / 'src/platform/common'),
                            str(src), str(ROOT / 'src/exec.c'), '-o', str(exe)], check=True, timeout=60)
            out = subprocess.run([str(exe)], check=True, capture_output=True, text=True, timeout=60)
        self.assertEqual(out.stdout.strip(), 'ok')


if __name__ == '__main__':
    unittest.main()
