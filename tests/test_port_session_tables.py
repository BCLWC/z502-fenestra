"""The smaller number of tables a camera may give to each module (FX_PORT_SESSION_TABLES)."""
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
#include "port_worker.h"

int main(void)
{
    const FxModuleStacks stacks = {65536u, 65536u};
    for (uint32_t image = 4096u; image <= 2u * 1048576u; image += 61440u) {
        FxExecLayout full = {0}, small = {0};
        assert(fx_exec_layout_stacks(20480u, 65536u, image, 32768u, 0u, stacks, &full) == FX_OK);
        assert(fx_port_session_layout_stacks(65536u, image, stacks, &small) == FX_OK);
        assert(small.tables == 11u && full.tables > small.tables);
        /* every part in its place, none over the next one */
        assert(small.user_tables == small.private_tables + small.tables * 4096u);
        assert(small.native_stack == small.user_tables + small.tables * 4096u + 4096u);
        assert(small.api == small.native_stack + small.native_stack_bytes);
        assert(small.exchange == small.api + 4096u);
        assert(small.user_stack > small.extra && small.expected == small.user_stack + small.user_stack_bytes + 4096u);
        assert(small.staging == small.expected + small.image_bytes / 4096u * 8u);
        assert(small.image >= small.staging + small.image_bytes / 4096u * 8u && !(small.image & 4095u));
        assert(small.bytes == small.image + small.image_bytes);
        assert(small.native_stack_bytes == full.native_stack_bytes && small.user_stack_bytes == full.user_stack_bytes);
    }
    puts("ok");
    return 0;
}
"""


class PortSessionTablesTests(unittest.TestCase):
    def test_parts_follow_each_other_with_fewer_tables(self) -> None:
        cc = shutil.which('clang') or shutil.which('cc')
        if not cc:
            self.skipTest('C compiler required')
        # Only the two layout functions of the session are needed.
        text = (ROOT / 'src/platform/common/port_module_session.c').read_text(encoding='utf-8')
        begin = text.index('FxResult fx_port_session_layout_stacks(')
        part = text[begin:text.index('FxResult fx_port_session_init(', begin)]
        part = part.replace('(uint32_t)sizeof(FxPortModuleSession)', '20480u').replace('EXCHANGE', '32768u')
        part = part.replace('if(package>PACKAGE || image>IMAGE)return FX_BOUNDS;', '')
        strip = '-Wl,-dead_strip' if sys.platform == 'darwin' else '-Wl,--gc-sections'
        with tempfile.TemporaryDirectory() as tmp:
            src, exe = Path(tmp) / 't.c', Path(tmp) / 't'
            src.write_text(SOURCE.replace('int main(void)', part + '\nint main(void)'), encoding='utf-8')
            subprocess.run([cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-DFX_PORT_SESSION_TABLES=10u',
                            '-DFX_EXEC_UNIT_TEST=1', '-fsanitize=undefined', '-ffunction-sections', strip,
                            '-I', str(ROOT / 'include'), '-I', str(ROOT / 'src'), '-I', str(ROOT / 'src/platform/common'),
                            str(src), str(ROOT / 'src/exec.c'), '-o', str(exe)], check=True, timeout=60)
            out = subprocess.run([str(exe)], check=True, capture_output=True, text=True, timeout=60)
        self.assertEqual(out.stdout.strip(), 'ok')


if __name__ == '__main__':
    unittest.main()
