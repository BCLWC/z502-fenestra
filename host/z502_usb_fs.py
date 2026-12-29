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

OP_STATUS = 1
OP_FS_LIST = 20
OP_FS_READ_BEGIN = 21
OP_FS_READ_CHUNK = 22
OP_FS_READ_END = 23
OP_FS_WRITE_BEGIN = 24
OP_FS_WRITE_CHUNK = 25
OP_FS_WRITE_COMMIT = 26
OP_FS_WRITE_ABORT = 27
OP_FS_DELETE = 28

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


if __name__ == '__main__':
    run_cli()
