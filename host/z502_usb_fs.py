"""Single-session USB/PTP client for Z50II FDBG v2 FENESTRA/ card-FS operations.

Inert on import: USB is opened only on explicit CLI invocation or FdbgClient use.
"""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import time
import zlib

_HOST_DIR = str(Path(__file__).resolve().parent)
if _HOST_DIR not in sys.path:
    sys.path.insert(0, _HOST_DIR)

from ptp_client import Client  # noqa: E402
from ptp_transport import open_native_transport  # noqa: E402

PTP_OP_FDBG = 10
FDBG_VERSION = 2
FDBG_HEADER = struct.Struct('<4s7I')
FDBG_STATUS_FMT = struct.Struct('<8I')
FDBG_DIR_RECORD = struct.Struct('<48sQII')
FDBG_CAVE_RECORD = struct.Struct('<QQIIQQIIIIII')
CAVE_NAMES = ('cave_primary', 'cave_secondary', 'solid_rwdata_tail')

OP_STATUS = 1
OP_POOL_STAT = 2
OP_CAVE_PROBE = 3
OP_CAVE_STAT = 4
OP_FS_LIST = 20
OP_FS_READ_BEGIN = 21
OP_FS_READ_CHUNK = 22
OP_FS_READ_END = 23
OP_FS_WRITE_BEGIN = 24
OP_FS_WRITE_CHUNK = 25
OP_FS_WRITE_COMMIT = 26
OP_FS_WRITE_ABORT = 27
OP_FS_DELETE = 28
OP_HOT_RELOAD = 30
OP_HOT_STATUS = 31
OP_HOT_LIST = 32
OP_HOT_UNLOAD = 33

HOT_PLUGIN_RECORD = struct.Struct('<48sIIII')
HOT_STATUS_FMT = struct.Struct('<5I')
HOT_STATE_NAMES = {0: 'IDLE', 1: 'SCAN', 2: 'STOPPING', 3: 'WAIT_READY'}
HOT_RESULT_NAMES = {
    0: 'NONE', 1: 'RUNNING', 2: 'UPDATED', 3: 'NO_CHANGE',
    4: 'BUSY_STATE', 5: 'BUSY_MENU', 6: 'FAILED', 7: 'NEED_REBOOT', 8: 'NOT_FOUND',
}
WORKER_PHASE_NAMES = {
    0: 'EMPTY', 1: 'LOADING', 2: 'ACTIVE', 3: 'STOPPING',
    4: 'QUIESCED', 5: 'FAULT', 6: 'FINISHED',
}

ERR_NAMES = {
    0: 'OK',
    1: 'DENIED (enable Developer Mode on camera; memory/protected delete refused)',
    2: 'ARGUMENT',
    3: 'PATH (not allowed under FENESTRA/)',
    4: 'STATE (card unmounted or busy transaction)',
    5: 'IO',
    6: 'CRC mismatch',
    7: 'LIMIT (file exceeds 16 MiB)',
    8: 'NOT_FOUND',
    9: 'UNSUPPORTED',
}


class FdbgError(RuntimeError):
    def __init__(self, code, op=0):
        self.code = int(code)
        self.op = int(op)
        label = ERR_NAMES.get(self.code, f'CODE_{self.code}')
        super().__init__(f'FDBG op={self.op} error={self.code}: {label}')


def encode_request(op, req_id, arg0=0, arg1=0, payload=b''):
    data = bytes(payload)
    return FDBG_HEADER.pack(b'FDBG', FDBG_VERSION, op, req_id, arg0, arg1, len(data), 0) + data


def decode_reply(raw, expected_op, expected_id):
    if len(raw) < FDBG_HEADER.size:
        raise ValueError('truncated FDBR header')
    magic, ver, op, req_id, status, arg0, arg1, plen = FDBG_HEADER.unpack_from(raw, 0)
    if magic != b'FDBR' or ver != FDBG_VERSION:
        raise ValueError('invalid FDBR magic/version')
    if op != expected_op or req_id != expected_id:
        raise ValueError(f'FDBR mismatch: got op={op} id={req_id}, expected op={expected_op} id={expected_id}')
    if plen != len(raw) - FDBG_HEADER.size:
        raise ValueError('FDBR payload length mismatch')
    if status != 0:
        raise FdbgError(status, op)
    return arg0, arg1, bytes(raw[FDBG_HEADER.size:])


class FdbgClient:
    def __init__(self, ptp_client, *, timeout=15.0):
        self.ptp = ptp_client
        self.timeout = timeout
        self._req_id = 0
        self.max_chunk = max(128, min(12288, int(ptp_client.payload_limit) - FDBG_HEADER.size))

    def call(self, op, arg0=0, arg1=0, payload=b''):
        self._req_id += 1
        req_id = self._req_id
        frame = encode_request(op, req_id, arg0, arg1, payload)
        raw = self.ptp.query(PTP_OP_FDBG, frame, timeout=self.timeout)
        return decode_reply(raw, op, req_id)

    def status(self):
        _, _, data = self.call(OP_STATUS)
        if len(data) != FDBG_STATUS_FMT.size:
            raise ValueError('unexpected FDBG status length')
        ver, flags, max_chunk, drive, ops_ok, ops_denied, bytes_rd, bytes_wr = FDBG_STATUS_FMT.unpack(data)
        if max_chunk >= 64:
            self.max_chunk = min(max_chunk, max(64, int(self.ptp.payload_limit) - FDBG_HEADER.size))
        return {
            'version': ver,
            'dev_mode': bool(flags & 1),
            'card_mounted': bool(flags & 2),
            'ext_buffers': bool(flags & 4),
            'read_active': bool(flags & 8),
            'write_active': bool(flags & 16),
            'max_chunk': max_chunk,
            'drive': chr(drive) if 32 <= drive < 127 else '?',
            'ops_ok': ops_ok,
            'ops_denied': ops_denied,
            'bytes_read': bytes_read_val(bytes_rd),
            'bytes_written': bytes_wr,
        }

    def pool_stat(self):
        _, _, data = self.call(OP_POOL_STAT)
        if len(data) != FDBG_STATUS_FMT.size:
            raise ValueError('unexpected FDBG pool_stat length')
        p0_free, p0_lrg, p1_free, p1_lrg, h_bud, h_left, p0_tot, p1_tot = FDBG_STATUS_FMT.unpack(data)
        return {
            'pool0_general': {
                'total_bytes': p0_tot, 'free_bytes': p0_free, 'largest_bytes': p0_lrg,
                'free_kib': round(p0_free / 1024.0, 1), 'largest_kib': round(p0_lrg / 1024.0, 1),
            },
            'pool1_heap': {
                'total_bytes': p1_tot, 'free_bytes': p1_free, 'largest_bytes': p1_lrg,
                'free_kib': round(p1_free / 1024.0, 1), 'largest_kib': round(p1_lrg / 1024.0, 1),
            },
            'session_heap_borrow': {
                'budget_kib': round(h_bud / 1024.0, 1),
                'used_kib': round((h_bud - h_left) / 1024.0, 1) if h_bud >= h_left else 0.0,
                'left_kib': round(h_left / 1024.0, 1),
            },
        }

    def cave_probe(self):
        count, rec_bytes, data = self.call(OP_CAVE_PROBE)
        if rec_bytes != FDBG_CAVE_RECORD.size or len(data) != count * FDBG_CAVE_RECORD.size:
            raise ValueError('unexpected FDBG cave_probe payload size')
        rows = []
        for i in range(count):
            (rx_va, rw_va, pages, flags, par_rx0, par_rw0,
             mapped_rw, nz_pages, first_nz, last_nz, hash32, par_rww) = FDBG_CAVE_RECORD.unpack_from(
                data, i * FDBG_CAVE_RECORD.size)
            rows.append({
                'name': CAVE_NAMES[i] if i < len(CAVE_NAMES) else f'region_{i}',
                'rx_va': f'{rx_va:#x}' if rx_va else None,
                'rw_va': f'{rw_va:#x}',
                'total_pages': pages,
                'total_kib': pages * 4,
                'mapped_rw_pages': mapped_rw,
                'rx_mapped_ok': bool(flags & 1),
                'rx_end_mapped_ok': bool(flags & 2),
                'rw_all_mapped_wb_rw': bool(flags & 4),
                'rw_all_zero': bool(flags & 8),
                'nonzero_pages': nz_pages,
                'first_nz_off': None if first_nz == 0xffffffff else f'{first_nz:#x}',
                'last_nz_off': None if last_nz == 0xffffffff else f'{last_nz:#x}',
                'hash32': f'{hash32:08x}',
                'par_rx_first': f'{par_rx0:#018x}',
                'par_rw_first': f'{par_rw0:#018x}',
                'par_rw_w_first': f'{par_rww:#010x}',
            })
        return {'regions': rows}

    def cave_stat(self):
        _, _, data = self.call(OP_CAVE_STAT)
        if len(data) != FDBG_STATUS_FMT.size:
            raise ValueError('unexpected FDBG cave_stat length')
        ready, tot, free_b, lrg, used, peak, active, allocs = FDBG_STATUS_FMT.unpack(data)
        return {
            'ready': bool(ready),
            'total_kib': round(tot / 1024.0, 1),
            'free_kib': round(free_b / 1024.0, 1),
            'largest_kib': round(lrg / 1024.0, 1),
            'used_kib': round(used / 1024.0, 1),
            'peak_used_kib': round(peak / 1024.0, 1),
            'active_blocks': active,
            'alloc_total': allocs,
        }

    def list_dir(self, subdir=''):
        entries = []
        offset = 0
        encoded = subdir.encode('ascii')
        while True:
            count, has_more, data = self.call(OP_FS_LIST, offset, 0, encoded)
            if len(data) != count * FDBG_DIR_RECORD.size:
                raise ValueError('unexpected FS_LIST payload size')
            for i in range(count):
                raw_name, size, attr, _ = FDBG_DIR_RECORD.unpack_from(data, i * FDBG_DIR_RECORD.size)
                name = raw_name.split(b'\0', 1)[0].decode('ascii', errors='replace')
                entries.append({'name': name, 'size': size, 'is_dir': bool(attr & 0x10)})
            if not has_more or count == 0:
                break
            offset += count
        return entries

    def read_file(self, remote):
        max_chunk, _, _ = self.call(OP_FS_READ_BEGIN, 0, 0, remote.encode('ascii'))
        chunk_size = max(64, min(max_chunk or self.max_chunk, self.max_chunk))
        buf = bytearray()
        crc = 0
        try:
            while True:
                eof, running_crc, data = self.call(OP_FS_READ_CHUNK, len(buf), chunk_size)
                if data:
                    buf.extend(data)
                    crc = zlib.crc32(data, crc) & 0xffffffff
                if running_crc != crc:
                    raise FdbgError(6, OP_FS_READ_CHUNK)
                if eof:
                    break
        except BaseException:
            try:
                self.call(OP_FS_READ_END)
            except Exception:
                pass
            raise
        total, final_crc, _ = self.call(OP_FS_READ_END)
        if total != len(buf) or final_crc != crc:
            raise FdbgError(6, OP_FS_READ_END)
        return bytes(buf), crc

    def write_file(self, remote, data):
        blob = bytes(data)
        expected_crc = zlib.crc32(blob) & 0xffffffff
        max_chunk, _, _ = self.call(OP_FS_WRITE_BEGIN, len(blob), expected_crc, remote.encode('ascii'))
        chunk_size = max(64, min(max_chunk or self.max_chunk, self.max_chunk))
        try:
            offset = 0
            while offset < len(blob):
                piece = blob[offset:offset + chunk_size]
                self.call(OP_FS_WRITE_CHUNK, offset, 0, piece)
                offset += len(piece)
            written, committed_crc, _ = self.call(OP_FS_WRITE_COMMIT, expected_crc)
        except BaseException:
            try:
                self.call(OP_FS_WRITE_ABORT)
            except Exception:
                pass
            raise
        if written != len(blob) or committed_crc != expected_crc:
            raise FdbgError(6, OP_FS_WRITE_COMMIT)
        return {'bytes': written, 'crc32': f'{committed_crc:08x}', 'sha256': hashlib.sha256(blob).hexdigest()}

    def delete_file(self, remote):
        self.call(OP_FS_DELETE, 0, 0, remote.encode('ascii'))
        return {'deleted': remote}

    def hot_list(self):
        plugins = []
        offset = 0
        while True:
            count, has_more, data = self.call(OP_HOT_LIST, offset, 0)
            if len(data) != count * HOT_PLUGIN_RECORD.size:
                raise ValueError('unexpected HOT_LIST payload size')
            for i in range(count):
                raw_name, phase, gen, flags, slot = HOT_PLUGIN_RECORD.unpack_from(data, i * HOT_PLUGIN_RECORD.size)
                name = raw_name.split(b'\0', 1)[0].decode('ascii', errors='replace')
                plugins.append({
                    'slot': slot, 'file': name,
                    'phase': WORKER_PHASE_NAMES.get(phase, f'PHASE_{phase}'),
                    'phase_code': phase, 'generation': gen,
                    'responded': bool(flags & 1), 'resident': bool(flags & 2),
                })
            if not has_more or count == 0:
                break
            offset += count
        return plugins

    def hot_status(self):
        _, _, data = self.call(OP_HOT_STATUS)
        if len(data) != HOT_STATUS_FMT.size:
            raise ValueError('unexpected HOT_STATUS payload size')
        st, res, upd, fail, skip = HOT_STATUS_FMT.unpack(data)
        return {
            'state': HOT_STATE_NAMES.get(st, f'STATE_{st}'), 'state_code': st,
            'result': HOT_RESULT_NAMES.get(res, f'RESULT_{res}'), 'result_code': res,
            'updated': upd, 'failed': fail, 'skipped': skip,
        }

    def wait_hot_idle(self, timeout=20.0):
        deadline = time.monotonic() + timeout
        while True:
            st = self.hot_status()
            if st['state_code'] == 0 and st['result_code'] != 1:
                return st
            if time.monotonic() >= deadline:
                raise TimeoutError(f'hot-reload did not finish within {timeout}s (last={st})')
            time.sleep(0.08)

    def hot_reload(self, target='', *, wait=True, timeout=20.0):
        self.call(OP_HOT_RELOAD, 0, 0, target.encode('ascii'))
        return self.wait_hot_idle(timeout=timeout) if wait else {'queued': True, 'target': target}

    def hot_unload(self, target, *, wait=True, timeout=20.0):
        self.call(OP_HOT_UNLOAD, 0, 0, target.encode('ascii'))
        return self.wait_hot_idle(timeout=timeout) if wait else {'queued': True, 'target': target}


def bytes_read_val(v):
    return int(v)


def _stop_macos_ptpcamerad():
    if sys.platform == 'darwin':
        subprocess.run(['killall', '-9', 'ptpcamerad'], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        time.sleep(0.05)


def _collect_sync_items(fenestra_dir):
    root = Path(fenestra_dir)
    if not root.is_dir():
        raise FileNotFoundError(f'directory not found: {root}')
    items = []
    plug_dir = root / 'PLUGINS'
    if plug_dir.is_dir():
        for p in sorted(plug_dir.iterdir()):
            if p.is_file() and p.suffix.upper() == '.WLM' and not p.name.startswith('._'):
                items.append((p, f'PLUGINS/{p.name}'))
    port_dir = root / 'PORTS'
    if port_dir.is_dir():
        for p in sorted(port_dir.iterdir()):
            if p.is_file() and p.suffix.upper() == '.BIN' and not p.name.startswith('._'):
                items.append((p, f'PORTS/{p.name}'))
    bp = root / 'BOOTPKG.BIN'
    if bp.is_file():
        items.append((bp, 'BOOTPKG.BIN'))
    return items


def run_cli(argv=None):
    ap = argparse.ArgumentParser(description='Single-session Z50II USB FDBG v2 FENESTRA/ file client')
    ap.add_argument('--profile', default='z50ii-c103')
    ap.add_argument('--timeout-ms', type=int, default=15000)
    ap.add_argument('--macos-reclaim', action='store_true',
                    help='stop user ptpcamerad and reclaim orphaned 0x201e session on macOS')
    ap.add_argument('--serial', default=None)
    ap.add_argument('--device-index', type=int, default=None)
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('status')
    sub.add_parser('pools')
    sub.add_parser('probe-caves')
    p_ls = sub.add_parser('ls')
    p_ls.add_argument('subdir', nargs='?', default='')
    p_get = sub.add_parser('get')
    p_get.add_argument('remote')
    p_get.add_argument('host_path', type=Path)
    p_put = sub.add_parser('put')
    p_put.add_argument('host_path', type=Path)
    p_put.add_argument('remote')
    p_rm = sub.add_parser('rm')
    p_rm.add_argument('remote')
    p_sync = sub.add_parser('sync-card')
    p_sync.add_argument('fenestra_dir', type=Path)
    sub.add_parser('plugins')
    p_rel = sub.add_parser('reload')
    p_rel.add_argument('target', nargs='?', default='')
    p_unl = sub.add_parser('unload')
    p_unl.add_argument('target')
    p_hput = sub.add_parser('hot-put')
    p_hput.add_argument('host_path', type=Path)
    p_hput.add_argument('name', nargs='?', default='')
    args = ap.parse_args(argv)

    if args.macos_reclaim:
        _stop_macos_ptpcamerad()
    with open_native_transport(args.profile, serial=args.serial, device_index=args.device_index,
                               timeout_ms=args.timeout_ms, reclaim_session=args.macos_reclaim) as transport:
        ptp = Client(transport, timeout=max(5.0, args.timeout_ms / 1000.0))
        hello = ptp.hello()
        fdbg = FdbgClient(ptp, timeout=max(5.0, args.timeout_ms / 1000.0))
        if args.cmd == 'status':
            st = fdbg.status()
            st['payload_limit'] = hello['payload_limit']
            st['capabilities'] = hello['capabilities']
            print(json.dumps(st, indent=2))
        elif args.cmd == 'pools':
            out = fdbg.pool_stat()
            try:
                out['cave_pool'] = fdbg.cave_stat()
            except FdbgError:
                pass
            print(json.dumps(out, indent=2))
        elif args.cmd == 'probe-caves':
            print(json.dumps(fdbg.cave_probe(), indent=2))
        elif args.cmd == 'ls':
            print(json.dumps(fdbg.list_dir(args.subdir), indent=2))
        elif args.cmd == 'get':
            t0 = time.monotonic()
            data, crc = fdbg.read_file(args.remote)
            dt = max(1e-6, time.monotonic() - t0)
            args.host_path.parent.mkdir(parents=True, exist_ok=True)
            args.host_path.write_bytes(data)
            print(json.dumps({
                'remote': args.remote, 'host_path': str(args.host_path), 'bytes': len(data),
                'crc32': f'{crc:08x}', 'sha256': hashlib.sha256(data).hexdigest(),
                'kbps': round(len(data) / 1024.0 / dt, 1),
            }, indent=2))
        elif args.cmd == 'put':
            data = args.host_path.read_bytes()
            t0 = time.monotonic()
            res = fdbg.write_file(args.remote, data)
            dt = max(1e-6, time.monotonic() - t0)
            res.update({'host_path': str(args.host_path), 'remote': args.remote,
                        'kbps': round(len(data) / 1024.0 / dt, 1)})
            print(json.dumps(res, indent=2))
        elif args.cmd == 'rm':
            print(json.dumps(fdbg.delete_file(args.remote), indent=2))
        elif args.cmd == 'sync-card':
            items = _collect_sync_items(args.fenestra_dir)
            results = []
            for local_path, remote_path in items:
                data = local_path.read_bytes()
                t0 = time.monotonic()
                res = fdbg.write_file(remote_path, data)
                dt = max(1e-6, time.monotonic() - t0)
                res.update({'remote': remote_path, 'kbps': round(len(data) / 1024.0 / dt, 1)})
                results.append(res)
            print(json.dumps({'synced': len(results), 'files': results}, indent=2))
        elif args.cmd == 'plugins':
            print(json.dumps(fdbg.hot_list(), indent=2))
        elif args.cmd == 'reload':
            hr = fdbg.hot_reload(args.target, timeout=max(20.0, args.timeout_ms / 1000.0))
            print(json.dumps(hr, indent=2))
            if hr['result'] not in ('UPDATED', 'NO_CHANGE'):
                sys.exit(2)
        elif args.cmd == 'unload':
            hr = fdbg.hot_unload(args.target, timeout=max(20.0, args.timeout_ms / 1000.0))
            print(json.dumps(hr, indent=2))
            if hr['result'] not in ('UPDATED', 'NO_CHANGE'):
                sys.exit(2)
        elif args.cmd == 'hot-put':
            name = args.name or args.host_path.name
            remote = name if '/' in name or '\\' in name else f'PLUGINS/{name}'
            base_name = remote.replace('\\', '/').rsplit('/', 1)[-1]
            if not base_name.upper().endswith('.WLM'):
                raise SystemExit('error: hot-put target must end with .wlm')
            data = args.host_path.read_bytes()
            t0 = time.monotonic()
            wr = fdbg.write_file(remote, data)
            dt = max(1e-6, time.monotonic() - t0)
            wr.update({'host_path': str(args.host_path), 'remote': remote,
                       'kbps': round(len(data) / 1024.0 / dt, 1)})
            hr = fdbg.hot_reload(base_name, timeout=max(20.0, args.timeout_ms / 1000.0))
            out = {'upload': wr, 'reload': hr}
            if hr['result'] == 'UPDATED':
                out['note'] = 'if BOOTPKG.BIN is on card, update or remove it for persistence across cold reboot'
            print(json.dumps(out, indent=2))
            if hr['result'] not in ('UPDATED', 'NO_CHANGE'):
                sys.exit(2)


if __name__ == '__main__':
    run_cli()
