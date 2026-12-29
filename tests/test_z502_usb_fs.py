"""Host tests for host/z502_usb_fs.py and opt-in UsbPtp reclaim_session."""
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'host'))

import ptp_client  # noqa: E402
import ptp_usb  # noqa: E402
import z502_usb_fs as ufs  # noqa: E402


class FakePtpClient:
    def __init__(self, payload_limit=16384):
        self.payload_limit = payload_limit
        self.files = {}
        self.rd = None
        self.wr = None
        self.corrupt_next_read = False
        self.io_err_next_read = False
        self.fail_read_end_state = False
        self.last_timeout = None
        self.hot_plugins = [{'slot': 0, 'file': 'SHUTTR.WLM', 'phase': 2, 'gen': 1, 'flags': 1}]
        self.hot_state = (0, 0, 0, 0, 0)
        self.hot_polls = 0
        self.last_hot_req = None

    def query(self, op, frame, *, timeout=None):
        self.last_timeout = timeout
        assert op == ufs.PTP_OP_FDBG
        magic, ver, fop, rid, arg0, arg1, plen, rsv = ufs.FDBG_HEADER.unpack_from(frame, 0)
        assert magic == b'FDBG' and ver == 2 and rsv == 0
        payload = frame[32:32 + plen]

        def reply(status, a0=0, a1=0, data=b''):
            return ufs.FDBG_HEADER.pack(b'FDBR', 2, fop, rid, status, a0, a1, len(data)) + data

        if fop == ufs.OP_STATUS:
            return reply(0, data=ufs.FDBG_STATUS_FMT.pack(2, 7, 12288, ord('A'), 1, 0, 0, 0))
        if fop == ufs.OP_FS_LIST:
            sub = payload.decode('ascii').upper()
            prefix = f'{sub}/' if sub else ''
            names = sorted(k[len(prefix):] for k in self.files if k.startswith(prefix) and '/' not in k[len(prefix):])
            page = names[arg0:arg0 + 2]
            more = 1 if arg0 + len(page) < len(names) else 0
            body = b''.join(ufs.FDBG_DIR_RECORD.pack(n.encode('ascii'), len(self.files[prefix + n]), 0, 0) for n in page)
            return reply(0, len(page), more, body)
        if fop == ufs.OP_FS_READ_BEGIN:
            key = payload.decode('ascii').upper()
            if key not in self.files:
                return reply(8)
            self.rd = [key, 0, 0]
            return reply(0, 12288, 0)
        if fop == ufs.OP_FS_READ_CHUNK:
            key, off, crc = self.rd
            data = self.files[key]
            piece = data[off:off + (arg1 or 12288)]
            off += len(piece)
            crc = zlib.crc32(piece, crc) & 0xffffffff
            if self.io_err_next_read:
                self.io_err_next_read = False
                self.rd = None
                return reply(5)
            if self.corrupt_next_read and piece:
                self.corrupt_next_read = False
                piece = bytes([piece[0] ^ 0xff]) + piece[1:]
            self.rd = [key, off, crc]
            return reply(0, 1 if not piece else 0, crc, piece)
        if fop == ufs.OP_FS_READ_END:
            if self.fail_read_end_state or self.rd is None:
                self.fail_read_end_state = False
                return reply(4)
            _, off, crc = self.rd
            self.rd = None
            return reply(0, off, crc)
        if fop == ufs.OP_FS_WRITE_BEGIN:
            key = payload.decode('ascii').upper()
            self.wr = [key, arg0, arg1, bytearray(), 0]
            return reply(0, 12288, 0)
        if fop == ufs.OP_FS_WRITE_CHUNK:
            key, exp_n, exp_crc, buf, crc = self.wr
            assert arg0 == len(buf)
            buf.extend(payload)
            crc = zlib.crc32(payload, crc) & 0xffffffff
            self.wr = [key, exp_n, exp_crc, buf, crc]
            return reply(0, len(buf), crc)
        if fop == ufs.OP_FS_WRITE_COMMIT:
            key, exp_n, exp_crc, buf, crc = self.wr
            self.wr = None
            if len(buf) != exp_n or crc != exp_crc or arg0 != exp_crc:
                return reply(6)
            self.files[key] = bytes(buf)
            return reply(0, len(buf), crc)
        if fop == ufs.OP_FS_WRITE_ABORT:
            self.wr = None
            return reply(0)
        if fop == ufs.OP_FS_DELETE:
            key = payload.decode('ascii').upper()
            if key not in self.files:
                return reply(8)
            del self.files[key]
            return reply(0)
        if fop == ufs.OP_HOT_LIST:
            page = self.hot_plugins[arg0:arg0 + 1]
            more = 1 if arg0 + len(page) < len(self.hot_plugins) else 0
            body = b''.join(ufs.HOT_PLUGIN_RECORD.pack(p['file'].encode('ascii'), p['phase'], p['gen'], p['flags'], p['slot']) for p in page)
            return reply(0, len(page), more, body)
        if fop == ufs.OP_HOT_RELOAD:
            self.last_hot_req = ('reload', payload.decode('ascii'))
            self.hot_polls = 1
            self.hot_state = (1, 1, 0, 0, 0)
            return reply(0)
        if fop == ufs.OP_HOT_UNLOAD:
            self.last_hot_req = ('unload', payload.decode('ascii'))
            self.hot_polls = 0
            self.hot_state = (0, 2, 1, 0, 0)
            return reply(0)
        if fop == ufs.OP_HOT_STATUS:
            if self.hot_polls > 0:
                self.hot_polls -= 1
                if self.hot_polls == 0:
                    self.hot_state = (0, 2, 1, 0, 0)
            return reply(0, data=ufs.HOT_STATUS_FMT.pack(*self.hot_state))
        return reply(9)


class Z502UsbFsTests(unittest.TestCase):
    def test_status_list_put_get_delete_and_crc_error(self) -> None:
        fake = FakePtpClient()
        cli = ufs.FdbgClient(fake, timeout=22.0)
        st = cli.status()
        self.assertEqual(fake.last_timeout, 22.0)
        self.assertTrue(st['dev_mode'] and st['card_mounted'] and st['ext_buffers'])
        self.assertEqual(st['max_chunk'], 12288)

        data = bytes((i * 29 + 7) & 0xff for i in range(30000))
        res = cli.write_file('PLUGINS/COLORLUT.WLM', data)
        self.assertEqual(res['bytes'], len(data))
        cli.write_file('PLUGINS/A.WLM', b'abc')
        cli.write_file('PLUGINS/B.WLM', b'def')

        entries = cli.list_dir('PLUGINS')
        self.assertEqual([e['name'] for e in entries], ['A.WLM', 'B.WLM', 'COLORLUT.WLM'])

        got, crc = cli.read_file('PLUGINS/COLORLUT.WLM')
        self.assertEqual(got, data)
        self.assertEqual(f'{crc:08x}', res['crc32'])

        fake.corrupt_next_read = True
        fake.fail_read_end_state = True
        with self.assertRaises(ufs.FdbgError) as ctx:
            cli.read_file('PLUGINS/COLORLUT.WLM')
        self.assertEqual(ctx.exception.code, 6)
        self.assertEqual(ctx.exception.op, ufs.OP_FS_READ_CHUNK)

        fake.io_err_next_read = True
        with self.assertRaises(ufs.FdbgError) as ctx:
            cli.read_file('PLUGINS/COLORLUT.WLM')
        self.assertEqual(ctx.exception.code, 5)
        self.assertEqual(ctx.exception.op, ufs.OP_FS_READ_CHUNK)

        cli.delete_file('PLUGINS/A.WLM')
        self.assertNotIn('PLUGINS/A.WLM', fake.files)

    def test_hot_reload_list_reload_unload(self) -> None:
        fake = FakePtpClient()
        fake.hot_plugins.append({'slot': 1, 'file': 'GRID.WLM', 'phase': 2, 'gen': 2, 'flags': 1})
        cli = ufs.FdbgClient(fake)
        lst = cli.hot_list()
        self.assertEqual([p['file'] for p in lst], ['SHUTTR.WLM', 'GRID.WLM'])
        self.assertEqual(lst[1]['phase'], 'ACTIVE')
        self.assertTrue(lst[1]['responded'])

        st = cli.hot_reload('GRID.WLM', timeout=5.0)
        self.assertEqual(fake.last_hot_req, ('reload', 'GRID.WLM'))
        self.assertEqual(st['result'], 'UPDATED')
        self.assertEqual(st['updated'], 1)

        st2 = cli.hot_unload('GRID.WLM', timeout=5.0)
        self.assertEqual(fake.last_hot_req, ('unload', 'GRID.WLM'))
        self.assertEqual(st2['result'], 'UPDATED')

    def test_collect_sync_items(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td) / 'FENESTRA'
            (root / 'PORTS').mkdir(parents=True)
            (root / 'PLUGINS').mkdir()
            (root / 'PORTS' / 'P_824B1C.BIN').write_bytes(b'p')
            (root / 'PORTS' / '._P_824B1C.BIN').write_bytes(b'mac')
            (root / 'BOOTPKG.BIN').write_bytes(b'b')
            (root / 'PLUGINS' / 'SHUTTR.WLM').write_bytes(b's')
            items = [(p.name, r) for p, r in ufs._collect_sync_items(root)]
            self.assertEqual(items, [
                ('SHUTTR.WLM', 'PLUGINS/SHUTTR.WLM'),
                ('P_824B1C.BIN', 'PORTS/P_824B1C.BIN'),
                ('BOOTPKG.BIN', 'BOOTPKG.BIN'),
            ])

    def test_usb_reclaim_session_opt_in_only(self) -> None:
        def make_dev_info():
            def pstr(s):
                enc = (s + '\0').encode('utf-16-le')
                return bytes([len(s) + 1]) + enc
            return (struct.pack('<HIH', 100, 6, 100) +
                    pstr('') + struct.pack('<H', 0) + (struct.pack('<I', 0) * 5) +
                    pstr('Nikon') + pstr('Z50_2') + pstr('V1.03') + pstr('0000'))

        for reclaim in (False, True):
            t = ptp_usb.UsbPtp(profile='z50ii-c103', reclaim_session=reclaim)
            seen_ops = []

            def fake_exchange(opcode, params, payload, maximum, tid):
                seen_ops.append(opcode)
                if opcode == 0x1001:
                    return make_dev_info()
                if opcode == 0x1002 and seen_ops.count(0x1002) == 1:
                    raise ptp_client.PtpError(0x201e)
                return b''

            class FakeDev:
                pass

            class FakeUtil:
                @staticmethod
                def claim_interface(dev, num): pass
                @staticmethod
                def release_interface(dev, num): pass
                @staticmethod
                def dispose_resources(dev): pass

            class FakeEp:
                def __init__(self, addr):
                    self.bmAttributes = 2
                    self.bEndpointAddress = addr
                    self.wMaxPacketSize = 512

            class FakeIntf:
                bInterfaceNumber = 0
                bInterfaceClass = 6
                bInterfaceSubClass = 1
                bInterfaceProtocol = 1
                bAlternateSetting = 0
                def __iter__(self):
                    return iter([FakeEp(0x81), FakeEp(0x02)])

            read_calls = []

            class FakeUsbTimeout(TimeoutError):
                pass

            class FakeUsbDev:
                def get_active_configuration(self): return [FakeIntf()]
                def is_kernel_driver_active(self, n): return False
                def read(self, ep, size, timeout=None):
                    read_calls.append((ep, size, timeout))
                    if len(read_calls) == 1:
                        return b'X' * 512
                    raise FakeUsbTimeout('empty')

            fake_util = FakeUtil()
            fake_core = type('C', (), {'find': staticmethod(lambda **kw: [FakeUsbDev()]),
                                       'NoBackendError': RuntimeError,
                                       'USBTimeoutError': FakeUsbTimeout})()
            fake_usb = type('U', (), {'util': fake_util, 'core': fake_core})()
            with patch.dict(sys.modules, {'usb': fake_usb,
                                          'usb.core': fake_core,
                                          'usb.util': fake_util}):
                with patch.object(t, '_exchange', side_effect=fake_exchange):
                    if not reclaim:
                        with self.assertRaises(ptp_client.PtpError) as ctx:
                            t.__enter__()
                        self.assertEqual(ctx.exception.code, 0x201e)
                        self.assertEqual(seen_ops, [0x1001, 0x1002])
                        self.assertEqual(read_calls, [])
                    else:
                        t.__enter__()
                        self.assertTrue(t.opened)
                        self.assertEqual(seen_ops, [0x1001, 0x1002, 0x1003, 0x1002])
                        self.assertEqual(len(read_calls), 2)
                        self.assertEqual(read_calls[0][0], 0x81)
                        t.close()
                        self.assertEqual(seen_ops[-1], 0x1003)

    def test_cli_hot_exit_codes_and_extension_check(self) -> None:
        class DummyTransport:
            def __enter__(self): return self
            def __exit__(self, *a): pass

        class DummyPtp:
            payload_limit = 16384
            def __init__(self, transport, timeout=5.0): pass
            def hello(self): return {'payload_limit': 16384, 'capabilities': 835}

        def make_fake_fdbg(result_name):
            class DummyFdbg:
                def __init__(self, ptp, timeout=15.0): pass
                def write_file(self, remote, data):
                    return {'bytes': len(data), 'crc32': '00000000', 'sha256': '00'}
                def hot_reload(self, target, timeout=20.0):
                    return {'state': 'IDLE', 'result': result_name, 'updated': 1 if result_name == 'UPDATED' else 0}
                def hot_unload(self, target, timeout=20.0):
                    return {'state': 'IDLE', 'result': result_name, 'updated': 1 if result_name == 'UPDATED' else 0}
            return DummyFdbg

        with tempfile.TemporaryDirectory() as td:
            wlm = Path(td) / 'TEST.WLM'
            wlm.write_bytes(b'abc')
            bad = Path(td) / 'BAD.EXE'
            bad.write_bytes(b'abc')
            with patch.object(ufs, 'open_native_transport', return_value=DummyTransport()), \
                 patch.object(ufs, 'Client', DummyPtp):
                with patch.object(ufs, 'FdbgClient', make_fake_fdbg('UPDATED')):
                    ufs.run_cli(['reload', 'TEST.WLM'])
                    ufs.run_cli(['unload', 'TEST.WLM'])
                    ufs.run_cli(['hot-put', str(wlm)])
                with patch.object(ufs, 'FdbgClient', make_fake_fdbg('NO_CHANGE')):
                    ufs.run_cli(['reload', ''])
                for bad_res in ('FAILED', 'NEED_REBOOT'):
                    with patch.object(ufs, 'FdbgClient', make_fake_fdbg(bad_res)):
                        for args in (['reload', 'TEST.WLM'], ['unload', 'TEST.WLM'], ['hot-put', str(wlm)]):
                            with self.assertRaises(SystemExit) as ctx:
                                ufs.run_cli(args)
                            self.assertEqual(ctx.exception.code, 2)
                with patch.object(ufs, 'FdbgClient', make_fake_fdbg('UPDATED')):
                    with self.assertRaises(SystemExit):
                        ufs.run_cli(['hot-put', str(bad)])


if __name__ == '__main__':
    unittest.main()
