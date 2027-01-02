"""Build the shared PIE DDR Fenestra Core (BOOT.BIN) and separate PIE DDR model Ports (SL-04 / SL-33)."""
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import zlib

from build_card_loader import LOADER, RESERVATION_END, branch, native_inputs
from card_payload import ADDRESS, PIE_MAX_BYTES, pack_pie, parse_header
from card_port_inputs import LINK_ROOT, SYMBOL
from core_sources import CORE_SHARED_SOURCES as SHARED, HOT_CORE_SOURCES, HOT_PORT_SOURCES
from file_io import prepare_output_dir, sha
from platform_profiles import (
    BASE,
    PROFILES as TARGETS,
    ROOT,
    boot_filename,
    firmware_tag,
    load,
    port_target_tag,
    target_build_descriptor,
)
from toolchain import resolve_cross_tool
from z50ii_service_specs import load_z50ii_module_services_spec
from z50ii_ui_theme import ui_theme_defines as _z50ii_ui_theme_defines
from z50ii_photo_finish import photo_finish_defines as _z50ii_photo_finish_defines

PAGE = 4096
PORT_MAGIC = 0x31504e46
PORT_ABI = 3
R_AARCH64_RELATIVE = 1027
SAFE_SYMBOL = re.compile(SYMBOL)
# FxCorePort v3 (144 B): 4I + 32s + 32s + 8I + 4Q (install, attach, dispatch, services)
HEADER = struct.Struct('<4I32s32s8I4Q')
PROFILES = (
    'fx_port_services',
    'fx_native_display_profile',
    'fx_native_linux_profile',
    'fx_native_ptp_profile',
    'fx_native_rtos_profile',
    'fx_native_ui_dispatch_profile',
)
FEATURES = ('FX_PLATFORM_PROFILE=1', 'FX_NATIVE_SCENE=1', 'FX_NATIVE_TASKS=1', 'FX_NATIVE_UI_INPUT=1')
CORE_INTERNAL_SKIP = frozenset({
    'fx_native_hooks',
    'fx_native_module_fault',
    'fx_native_apps_domain',
    'fx_native_mappings',
    'fx_native_module_loaded',
    'fx_native_module_bus',
    'fx_native_ui_dispatch_domain',
    'fx_native_apps_flush_native',
    'fx_native_ui_flush_owner',
    'fx_universal_core_start',
    'fx_core_exports',
    'fx_core_export_count',
    'fx_core_abi_descriptor',
    'fx_active_port',
    'fx_native_ui_dispatch_metadata',
    'fx_native_font_index_metadata',
})


def symbol_hash64(name: str) -> int:
    """Deterministic 64-bit truncated SHA-256 hash for dynamic Core->Port IAT binding."""
    return int.from_bytes(hashlib.sha256(b'FXSYM:' + name.encode('ascii')).digest()[:8], 'little')


def new_output(path, *, overwrite=False):
    return prepare_output_dir(path, root=ROOT, overwrite=overwrite, create=True)


def run(command, *args, timeout=180):
    cmd_str = str(command)
    if cmd_str == sys.executable or (Path(cmd_str).is_absolute() and Path(cmd_str).is_file()):
        executable = cmd_str
    else:
        executable = resolve_cross_tool(cmd_str)
    if not executable:
        raise RuntimeError(f'{command} is required (install LLVM or set FENESTRA_LLVM_BIN)')
    return subprocess.check_output([executable, *map(str, args)], cwd=ROOT, text=True, timeout=timeout)


def symbols(path):
    rows = dict()
    for line in run('llvm-nm', '--defined-only', '--print-size', path).splitlines():
        fields = line.split()
        if len(fields) == 4:
            address, size, kind, name = fields
            rows[name] = (int(address, 16), int(size, 16), kind)
        elif len(fields) == 3:
            address, kind, name = fields
            rows[name] = (int(address, 16), 0, kind)
    return rows


def undefined_symbols(objects):
    undef = set()
    for obj in objects:
        for line in run('llvm-nm', '--undefined-only', obj).splitlines():
            parts = line.split()
            if len(parts) == 2 and parts[0] == 'U':
                undef.add(parts[1])
    return undef


def defined_object_functions(objects):
    """Collect externally-visible function symbols ('T') defined across object files."""
    funcs = set()
    for obj in objects:
        for line in run('llvm-nm', '--defined-only', '--extern-only', obj).splitlines():
            parts = line.split()
            if len(parts) == 3 and parts[1] == 'T':
                name = parts[2]
                if name not in CORE_INTERNAL_SKIP and not name.startswith('fxi_') and SAFE_SYMBOL.fullmatch(name):
                    funcs.add(name)
    return sorted(funcs)


def extract_pie_image(elf_path: Path, table: dict) -> dict:
    """Extract clean PIE RX+RW bytes and compact R_AARCH64_RELATIVE relocation table from an ELF64."""
    raw = elf_path.read_bytes()
    if raw[:4] != b'\x7fELF' or raw[4] != 2 or raw[5] != 1:
        raise ValueError('expected 64-bit little-endian ELF')
    e_machine = struct.unpack_from('<H', raw, 18)[0]
    if e_machine != 183:
        raise ValueError(f'expected EM_AARCH64 (183), got {e_machine}')
    e_shoff = struct.unpack_from('<Q', raw, 40)[0]
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from('<HHH', raw, 58)
    if not e_shoff or not e_shnum:
        raise ValueError('ELF missing section headers')

    sections = []
    for idx in range(e_shnum):
        off = e_shoff + idx * e_shentsize
        sh_name, sh_type, sh_flags, sh_addr, sh_offset, sh_size, sh_link, sh_info, sh_addralign, sh_entsize = (
            struct.unpack_from('<IIQQQQIIQQ', raw, off)
        )
        sections.append(dict(
            sh_name=sh_name, sh_type=sh_type, sh_flags=sh_flags, sh_addr=sh_addr,
            sh_offset=sh_offset, sh_size=sh_size, sh_entsize=sh_entsize,
        ))
    shstr = sections[e_shstrndx]
    strtab = raw[shstr['sh_offset']:shstr['sh_offset'] + shstr['sh_size']]
    for sec in sections:
        end = strtab.find(b'\0', sec['sh_name'])
        sec['name'] = strtab[sec['sh_name']:end].decode('ascii', errors='replace')

    rx_bytes = table['__fx_pie_rx_end'][0]
    rw_file_end = table['__fx_pie_rw_file_end'][0]
    mem_end = table['__fx_pie_mem_end'][0]
    if rx_bytes < PAGE or (rx_bytes % PAGE) or rw_file_end < rx_bytes or (rw_file_end % 4) or mem_end < rw_file_end:
        raise ValueError(f'invalid PIE layout rx={rx_bytes:#x} rw_end={rw_file_end:#x} mem_end={mem_end:#x}')
    rw_file_bytes = rw_file_end - rx_bytes
    rw_mem_bytes = mem_end - rx_bytes
    total_mem = (mem_end + PAGE - 1) & ~(PAGE - 1)
    if total_mem > PIE_MAX_BYTES:
        raise ValueError(f'PIE image memory {total_mem:#x} exceeds {PIE_MAX_BYTES:#x}')

    buf = bytearray(rw_file_end)
    SHT_PROGBITS, SHT_RELA, SHT_REL, SHF_ALLOC = 1, 4, 9, 2
    META_SKIP = {'.dynamic', '.dynsym', '.dynstr', '.hash', '.gnu.hash', '.rela.dyn', '.rela.plt'}
    dynamic_ranges = []
    for sec in sections:
        if sec['name'] in META_SKIP:
            if sec['sh_size']:
                dynamic_ranges.append((sec['sh_addr'], sec['sh_addr'] + sec['sh_size']))
            continue
        if (sec['sh_flags'] & SHF_ALLOC) and sec['sh_type'] == SHT_PROGBITS and sec['sh_size']:
            addr, size = sec['sh_addr'], sec['sh_size']
            if addr + size > rw_file_end:
                raise ValueError(f'loaded PROGBITS section {sec["name"]} ({addr:#x}+{size:#x}) exceeds rw_file_end {rw_file_end:#x}')
            buf[addr:addr + size] = raw[sec['sh_offset']:sec['sh_offset'] + size]

    reloc_map = {}
    for sec in sections:
        if sec['sh_type'] == SHT_REL and sec['sh_size']:
            raise ValueError(f'unsupported SHT_REL section {sec["name"]}')
        if sec['sh_type'] == SHT_RELA and sec['sh_size']:
            if sec['name'] == '.rela.plt':
                raise ValueError('unexpected .rela.plt entries in PIE binary')
            entsize = sec['sh_entsize'] or 24
            if entsize != 24 or (sec['sh_size'] % 24):
                raise ValueError(f'invalid RELA entsize {entsize}')
            for off in range(sec['sh_offset'], sec['sh_offset'] + sec['sh_size'], 24):
                r_offset, r_info, r_addend = struct.unpack_from('<QQq', raw, off)
                r_type = r_info & 0xffffffff
                if r_type != R_AARCH64_RELATIVE:
                    raise ValueError(f'unsupported dynamic relocation type {r_type} at {r_offset:#x} in {sec["name"]}')
                if r_offset >= rw_file_end:
                    if any(a <= r_offset < b for a, b in dynamic_ranges):
                        continue
                    raise ValueError(f'R_AARCH64_RELATIVE at {r_offset:#x} targets .bss or outside loaded image')
                if (r_offset % 8) or r_offset > rw_file_end - 8:
                    raise ValueError(f'unaligned or out-of-bounds R_AARCH64_RELATIVE at {r_offset:#x}')
                if not 0 <= r_addend <= total_mem:
                    raise ValueError(f'R_AARCH64_RELATIVE addend {r_addend:#x} at {r_offset:#x} out of PIE bounds')
                if r_offset in reloc_map:
                    raise ValueError(f'duplicate relocation at {r_offset:#x}')
                reloc_map[r_offset] = r_addend
                struct.pack_into('<Q', buf, r_offset, r_addend)

    relocs = sorted(reloc_map.keys())
    return dict(
        image=bytes(buf),
        rx_bytes=rx_bytes,
        rw_file_bytes=rw_file_bytes,
        rw_mem_bytes=rw_mem_bytes,
        total_mem_bytes=total_mem,
        relocs=relocs,
    )


def compile_pie_sources(out, name, sources, *, defines=(), includes=(), timeout=180):
    inputs = []
    for i, source in enumerate(sources):
        obj = out / f'{name}-{i}.o'
        path = source if isinstance(source, Path) else (ROOT / source)
        rel = path.relative_to(ROOT).as_posix() if path.is_relative_to(ROOT) else path.name
        opt_flags = ['-O2', '-fno-unroll-loops'] if rel in HOT_CORE_SOURCES | HOT_PORT_SOURCES else ['-Oz']
        if path.suffix == '.c':
            no_fp = () if path.name == 'record_sound_dsp.c' else ('-mgeneral-regs-only',)
            args = [
                '-std=c11', *opt_flags, '-fpie', '-fvisibility=hidden',
                '-Wall', '-Wextra', '-Werror', '-Wconversion', '-Wshadow',
                '-DFX_FREESTANDING=1', '-ffreestanding', '-fno-builtin', *no_fp,
                '-mstrict-align', '-fno-stack-protector', '-fno-unwind-tables',
                '-fno-asynchronous-unwind-tables', '-ffunction-sections', '-fdata-sections',
            ]
        else:
            args = []
        inc_args = []
        for inc in includes:
            inc_args.extend(('-I', inc))
        run('clang', '--target=aarch64-none-elf', *args, *['-D' + value for value in defines],
            '-I', ROOT / 'include', '-I', ROOT / 'src', '-I', ROOT / 'src/platform/common',
            '-I', out, *inc_args, '-c', path, '-o', obj, timeout=timeout)
        inputs.append(obj)
    return inputs


def link_pie(out, name, objects, entry, *, flags=(), tail_rx='', timeout=180):
    script = out / f'{name}.ld'
    script.write_text(f'''ENTRY({entry})
SECTIONS {{
  . = 0x0;
  .blob : {{ KEEP(*(.fx_card_header)) }}
  .text : {{ *(.text*) }}
  .rodata : {{ *(.rodata*) *(.data.rel.ro*) *(.got*) }}
  {tail_rx}
  . = ALIGN(4096);
  __fx_pie_rx_end = .;
  .data : {{ *(.data*) }}
  . = ALIGN(4);
  __fx_pie_rw_file_end = .;
  .bss : {{ *(.bss*) *(COMMON) }}
  __fx_pie_mem_end = .;
  .dynamic : {{ *(.dynamic) }}
  .rela.dyn : {{ *(.rela.dyn) *(.rela.*) }}
  .dynsym : {{ *(.dynsym) }}
  .dynstr : {{ *(.dynstr) }}
  .hash : {{ *(.hash) }}
  .gnu.hash : {{ *(.gnu.hash) }}
  ASSERT(__fx_pie_mem_end <= {PIE_MAX_BYTES:#x}, "PIE image exceeds 16 MiB capacity")
  /DISCARD/ : {{ *(.comment) *(.eh_frame*) *(.note*) }}
}}
''', encoding='ascii')
    elf, response = out / f'{name}.elf', out / f'{name}.rsp'
    options = ('-m', 'aarch64elf', '-pie', '-Bsymbolic', '--gc-sections', '--no-undefined',
               '-z', 'nocopyreloc', '-z', 'norelro', '-T', script, *flags, *objects, '-o', elf)
    response.write_text('\n'.join('"' + (a.as_posix() if isinstance(a, Path) else a) + '"' for a in options),
                        encoding='utf-8')
    run('ld.lld', '@' + str(response), timeout=timeout)
    table = symbols(elf)
    pie = extract_pie_image(elf, table)
    if not 0 <= table[entry][0] < pie['rx_bytes']:
        raise ValueError(f'entry {entry} outside PIE RX region')
    return elf, pie, table


def build_core(destination, *, overwrite=False, timeout=180):
    out = new_output(destination, overwrite=overwrite)
    core_sources = (*SHARED, 'src/core_port.c', 'src/card_payload.c')
    objs = compile_pie_sources(out, 'main', core_sources, defines=(*FEATURES, 'FX_UNIVERSAL_CORE=1'), timeout=timeout)

    # Collect all Core exported functions and build sorted (hash64, addr) table (SL-33).
    export_names = defined_object_functions(objs)
    export_rows = sorted(((symbol_hash64(n), n) for n in export_names), key=lambda r: r[0])
    for i in range(1, len(export_rows)):
        if export_rows[i][0] == export_rows[i - 1][0]:
            raise ValueError(f'64-bit Core export hash collision: {export_rows[i - 1][1]} vs {export_rows[i][1]}')

    lines = [
        '.section .data.rel.ro.fx_core_exports,"aw",%progbits',
        '.p2align 3',
        '.global fx_core_exports',
        'fx_core_exports:',
        *(f'.quad {h:#018x}, {n}' for h, n in export_rows),
        '.section .rodata.fx_core_export_count,"a",%progbits',
        '.p2align 2',
        '.global fx_core_export_count',
        'fx_core_export_count:',
        f'.word {len(export_rows)}',
    ]
    export_src = out / 'core_exports_table.S'
    export_src.write_text('\n'.join(lines) + '\n', encoding='ascii')
    export_obj = compile_pie_sources(out, 'exports', (export_src,), defines=(*FEATURES, 'FX_UNIVERSAL_CORE=1'), timeout=timeout)

    elf, pie, table = link_pie(out, 'main', (*objs, *export_obj), 'fx_universal_core_start', timeout=timeout)
    entry = table['fx_universal_core_start'][0]

    # Compute canonical semantic Core<->Port ABI SHA-256 directly from Core's compiled descriptor (SL-33).
    desc_addr, desc_size, _ = table['fx_core_abi_descriptor']
    if desc_size < 40 or (desc_size % 4) != 0 or desc_addr + desc_size > pie['rx_bytes']:
        raise ValueError('invalid fx_core_abi_descriptor in Core ELF')
    desc_bytes = pie['image'][desc_addr:desc_addr + desc_size]
    core_abi_sha = hashlib.sha256(b'FXPORT-ABI-v3:' + desc_bytes).hexdigest()

    (out / 'main.bin').write_bytes(pie['image'])
    payload = pack_pie(pie['image'], pie['rx_bytes'], pie['rw_file_bytes'], pie['rw_mem_bytes'],
                       pie['relocs'], entry)
    card = out / 'FENESTRA'
    card.mkdir()
    (card / 'BOOT.BIN').write_bytes(payload)

    exports = {name: f'{h:016x}' for h, name in export_rows}
    report = dict(
        abi=PORT_ABI,
        pie=True,
        core_sha256=sha(pie['image']),
        core_abi_sha256=core_abi_sha,
        core_bytes=len(pie['image']),
        boot_bytes=len(payload),
        rx_bytes=pie['rx_bytes'],
        rw_file_bytes=pie['rw_file_bytes'],
        rw_mem_bytes=pie['rw_mem_bytes'],
        total_mem_bytes=pie['total_mem_bytes'],
        reloc_count=len(pie['relocs']),
        export_count=len(exports),
        entry=entry,
        exports=exports,
    )
    (out / 'core.json').write_text(json.dumps(report, indent=2) + '\n', encoding='ascii')
    return {key: value for key, value in report.items() if key != 'exports'}


def read_core(out):
    core = json.loads((out / 'core.json').read_bytes())
    payload = (out / 'FENESTRA/BOOT.BIN').read_bytes()
    image = (out / 'main.bin').read_bytes()
    parsed = parse_header(payload)
    if (core['abi'] != PORT_ABI or not core.get('pie') or
        core['core_bytes'] != len(image) or core['core_sha256'] != sha(image) or
        not parsed['pie'] or parsed['entry_offset'] != core['entry'] or
        parsed['pie']['rx_bytes'] != core['rx_bytes'] or
        parsed['pie']['rw_file_bytes'] != core['rw_file_bytes'] or
        parsed['pie']['rw_mem_bytes'] != core['rw_mem_bytes'] or
        parsed['pie']['reloc_count'] != core['reloc_count']):
        raise ValueError('Core receipt and PIE boot image differ')
    table = symbols(out / 'main.elf')
    pie = extract_pie_image(out / 'main.elf', table)
    if sha(image) != sha(pie['image']) or core['entry'] != table['fx_universal_core_start'][0]:
        raise ValueError('Core ELF does not match main.bin')
    desc_addr, desc_size, _ = table['fx_core_abi_descriptor']
    if desc_size < 40 or (desc_size % 4) != 0 or desc_addr + desc_size > pie['rx_bytes']:
        raise ValueError('invalid fx_core_abi_descriptor in Core ELF')
    want_abi = hashlib.sha256(b'FXPORT-ABI-v3:' + pie['image'][desc_addr:desc_addr + desc_size]).hexdigest()
    if core['core_abi_sha256'] != want_abi:
        raise ValueError('Core semantic ABI hash mismatch')
    for name, hex_hash in core['exports'].items():
        if name not in table or int(hex_hash, 16) != symbol_hash64(name) or not SAFE_SYMBOL.fullmatch(name):
            raise ValueError('Core export table integrity failure: ' + name)
    return core, payload


def native_link(target, firmware, out, *, native_capture=True, sensor_trace=False, event_trace=False,
                application_identity=None, port_defines=(), timeout=180):
    desc = target_build_descriptor(target)
    features = []
    if desc['supports_native_capture'] and native_capture:
        features.append('--native-capture')
    if desc['supports_trace_hooks']:
        if sensor_trace:
            features.append('--sensor-trace')
        if event_trace:
            features.append('--event-trace')
    if application_identity:
        features.extend(('--application-identity', application_identity))
    for d in port_defines:
        features.extend(('--port-define', d))
    run(sys.executable, '-B', ROOT / 'host' / desc['builder'], '--firmware', firmware, '--output-dir', out,
        '--card-port-inputs', '--timeout', str(timeout), *features, timeout=max(180, timeout * 4))
    return json.loads((out / 'port-inputs.json').read_bytes())


def native_objects(out, plan):
    objects = []
    for row in plan['objects']:
        if row['source'] in SHARED:
            continue
        image = (out / row['name']).resolve(strict=True)
        if image.parent != out or image.suffix != '.o' or image in objects or sha(image.read_bytes()) != row['sha256']:
            raise ValueError('invalid or duplicate native link input')
        objects.append(image)
    if not objects or not all(LINK_ROOT.fullmatch(flag) for flag in plan['roots']):
        raise ValueError('invalid native linker roots')
    return objects


def original_flow_pie(instruction, label):
    """Relocate one displaced stock instruction for a PIE DDR Port (64-bit PC-relative literal jumps)."""
    site, kind, args = instruction.address, instruction.mnemonic, instruction.op_str
    next_addr = site + 4
    if kind == 'b':
        target = int(args.removeprefix('#'), 0)
        return [f'ldr x16,{label}_tgt', 'br x16', '.balign 8', f'{label}_tgt: .quad {target:#x}']
    if kind == 'bl':
        target = int(args.removeprefix('#'), 0)
        return [
            f'ldr x30,{label}_ret', f'ldr x16,{label}_tgt', 'br x16',
            '.balign 8', f'{label}_ret: .quad {next_addr:#x}', f'{label}_tgt: .quad {target:#x}',
        ]
    if kind == 'blr' and args not in ('x30', 'lr'):
        return [f'ldr x30,{label}_ret', f'br {args}', '.balign 8', f'{label}_ret: .quad {next_addr:#x}']
    if kind.startswith('b.') or kind in ('cbz', 'cbnz', 'tbz', 'tbnz'):
        prefix, _, target_str = args.rpartition('#')
        target = int(target_str, 0)
        return [
            f'{kind} {prefix}{label}_taken',
            f'ldr x16,{label}_ret', 'br x16',
            f'{label}_taken:',
            f'ldr x16,{label}_tgt', 'br x16',
            '.balign 8', f'{label}_ret: .quad {next_addr:#x}', f'{label}_tgt: .quad {target:#x}',
        ]
    if kind not in {'add', 'and', 'br', 'cmp', 'ldr', 'ldp', 'ldrb', 'lsl', 'lsr', 'mov', 'movk',
                    'orr', 'ret', 'sub', 'subs', 'str', 'stp', 'strb'} or (kind == 'ldr' and '[' not in args):
        raise ValueError(f'unsupported displaced instruction at {site:#x}: {kind}')
    return [
        f'.inst {int.from_bytes(instruction.bytes, "little"):#x}',
        f'ldr x16,{label}_ret', 'br x16', '.balign 8', f'{label}_ret: .quad {next_addr:#x}',
    ]


def _u32_le(hex_word: str) -> str:
    return hex(int.from_bytes(bytes.fromhex(hex_word), 'little'))


def _z50ii_grid_defines(spec):
    """Derive the runtime route checks from the same records installed by the Port."""
    grid = spec['grid']
    symbols = {'property': (2, 'property'), 'write': (2, 'write'),
               'photo_parent': (1, 'parent'), 'video_parent': (1, 'parent'),
               'video_row': (1, 'row'), 'image': (6, 'image'), 'title': (6, 'title')}
    sites = {}
    for row in spec['routes']:
        if not row['symbol'].startswith('fx_z63_grid_'):
            continue
        name = row['symbol'].removeprefix('fx_z63_grid_')
        site, word = int(row['site'], 0), int(row['before'], 0)
        if name not in symbols or site in sites or site % 4:
            raise ValueError(f'invalid Grid route at {site:#x}')
        count, target = symbols[name]
        dest = int(grid['stock_' + target], 0)
        opcode = 0x94000000 if row['link'] else 0x14000000
        if (dest - site) % 4 or not -(1 << 27) <= dest - site < (1 << 27) or (
                opcode | (((dest - site) // 4) & 0x3ffffff)) != word:
            raise ValueError(f'Grid stock branch mismatch at {site:#x}')
        symbols[name] = count - 1, target
        sites[site] = word
    if any(count for count, _ in symbols.values()):
        raise ValueError('incomplete Grid routes')
    defines = ['FX_GRID_SESSION_MENU=1']
    for key, value in grid.items():
        if key in ('preview_res', 'video_preview_res', 'title_res'):
            if len(value) != 9:
                raise ValueError(f'invalid Grid resources: {key}')
            value = '{' + ','.join(value) + '}'
        defines.append(f'Z63_GRID_{key.upper()}={value}')
    pairs = ','.join(f'{{{site:#x},{word:#x}}}' for site, word in sites.items())
    defines.append('Z63_GRID_ROUTES={' + pairs + '}')
    return defines


def _z50ii_orientation_defines(spec, original=None):
    """Share the writer gates only with matching registers, calls and posture data."""
    orient = spec['orientation']
    symbols = {'fx_z63_orientation_sample_gate': 'sample',
               'fx_z63_orientation_copy_gate': 'copy',
               'fx_z63_orientation_close': 'close'}
    sites = {}
    defines = ['FX_ORIENTATION_HIGHLIGHT_GATES_ONLY=1']
    for row in spec['routes']:
        symbol = row['symbol']
        if not symbol.startswith('fx_z63_orientation_'):
            continue
        name = symbols.get(symbol)
        site, word = int(row['site'], 0), int(row['before'], 0)
        if (not name or name in sites or site in sites.values() or site % 4 or
                row['link'] is not (name != 'sample') or row.get('call_gate')):
            raise ValueError(f'invalid orientation route at {site:#x}')
        sites[name] = site
        if name == 'sample':
            # The shared gate replays ldr w8,[x20,#0x55c] and resumes at PC+4.
            if word != 0xb9455e88:
                raise ValueError('orientation sample instruction mismatch')
            defines.append(f'Z63_ORIENT_SAMPLE_RESUME={site + 4:#x}')
        else:
            dest = int(orient['stock_' + name], 0)
            if branch(site, dest, True) != struct.pack('<I', word):
                raise ValueError(f'orientation stock branch mismatch at {site:#x}')
            defines.append(f'Z63_ORIENT_STOCK_{name.upper()}={dest:#x}')
        defines.extend((f'Z63_ORIENT_{name.upper()}_SITE={site:#x}',
                        f'Z63_ORIENT_{name.upper()}_STOCK={word:#x}'))
    if len(sites) != len(symbols):
        raise ValueError('incomplete orientation routes')

    valid, posture = (int(orient[k], 0) for k in ('posture_valid', 'posture_word'))
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    if not (lo <= valid < hi and lo <= posture <= hi - 4 and posture % 4 == 0):
        raise ValueError('invalid orientation posture address')
    defines.extend((f'Z63_ORIENT_POSTURE_VALID={valid:#x}', f'Z63_ORIENT_POSTURE_WORD={posture:#x}'))
    if original is not None:
        def check(at, word):
            if at % 4 or at < BASE or original[at - BASE:at - BASE + 4] != struct.pack('<I', word):
                raise ValueError(f'orientation preimage mismatch at {at:#x}')

        # First sample increments the counter. Only video tkhd copies 36 bytes
        # to writer+0x12c followed by width/height loads, with x19 as writer.
        sample, copy = sites['sample'], sites['copy']
        check(sample - 0x2c, 0xaa0003f4)  # mov x20,x0
        check(sample + 8, 0x11000508)
        check(sample + 16, 0xb9055e88)
        check(copy - 0xb8, 0x528d0c81)  # mov w1,#0x6864 ('hd')
        check(copy - 0xb0, 0x72ae8d61)  # movk w1,#0x746b,lsl #16 ('tk')
        check(copy - 12, 0x9104b260)
        check(copy - 8, 0x52800482)
        check(copy - 4, 0x910083e1)
        check(copy + 4, 0xb9451a61)
        check(copy + 16, 0xb9451e61)
        check(sites['close'] - 4, 0xaa1303e0)  # mov x0,x19
        # Verify both MOVZ/MOVK sequences and the validity test in the stock
        # posture getter. The second load is a word at base + 0x90.
        getter = int(orient['posture_get_id'], 0)
        for start, address in ((getter, valid), (getter + 28, posture - 0x90)):
            for i, opcode in enumerate((0xd2800008, 0xf2a00008, 0xf2c00008, 0xf2e00008)):
                check(start + 4 * i, opcode | ((address >> (16 * i)) & 0xffff) << 5)
        check(getter + 16, 0x39400108)  # ldrb w8,[x8]
        check(getter + 20, 0x7100051f)  # cmp w8,#1
        check(getter + 24, 0x540000e1)  # b.ne fallback
        check(getter + 44, 0xb9409100)  # ldr w0,[x8,#0x90]
    return defines


def _z50ii_highlight_defines(spec, original=None):
    """Bind only the two fourth-slot copies and the mode-selected program copy."""
    hl = spec['highlight']
    base_reg, offset = hl['program_register'], int(hl['metering_offset'], 0)
    if (base_reg, offset) != ('x23', 0x1bf0):
        raise ValueError('unexpected highlight program layout')
    defines = [f'Z63_HL_PROG_BASE={base_reg}', f'Z63_HL_METER_OFFSET={offset:#x}']
    rescale = int(hl['stock_rescale'], 0)
    defines.append(f'Z63_HL_STOCK_RESCALE={rescale:#x}')
    sites = {}
    for row in spec['routes']:
        if not row['symbol'].startswith('fx_z63_highlight_'):
            continue
        name = row.get('path')
        site, word = int(row['site'], 0), int(row['before'], 0)
        target = 'program_gate' if name == 'prog' else 'rescale'
        if (name not in ('live', 'shot', 'prog') or name in sites or site in sites.values()
                or site < BASE or site % 4 or rescale < BASE or rescale % 4
                or row['symbol'] != 'fx_z63_highlight_' + target
                or row['link'] is not True or row.get('call_gate')
                or not 0 <= word < 1 << 32 or branch(site, rescale, True) != struct.pack('<I', word)):
            raise ValueError(f'invalid highlight route at {site:#x}')
        sites[name] = site
        defines.extend((f'Z63_HL_{name.upper()}_SITE={site:#x}', f'Z63_HL_{name.upper()}_STOCK={word:#x}'))
    if len(sites) != 3:
        raise ValueError('incomplete highlight routes')

    def read(at, size):
        if at < BASE or at + size > BASE + len(original):
            raise ValueError(f'highlight preimage mismatch at {at:#x}')
        return original[at - BASE:at - BASE + size]

    def check(at, *words):
        for i, word in enumerate(words):
            addr = at + 4 * i
            if read(addr, 4) != struct.pack('<I', word):
                raise ValueError(f'highlight preimage mismatch at {addr:#x}')

    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    for kind, suffix in (('photo', b''), ('video', b'Movie')):
        meta = hl[kind]
        setting, pid = int(meta['setting'], 0), int(meta['property'], 0)
        if not (lo <= setting <= hi - 4 and setting % 4 == 0 and pid >> 16 == 0x0700):
            raise ValueError(f'invalid highlight {kind} property')
        defines.append(f'Z63_HL_{kind.upper()}_SETTING={setting:#x}')
        if original is not None:
            # Resolve the DSID name and numeric property in parallel tables, then
            # follow the firmware's group / 24-byte record lookup to the RAM word.
            idx = meta['index']
            name = b'eDSID_Setting_MeasureMode' + suffix + b'\0'
            label = int.from_bytes(read(int(hl['dsid_names'], 0) + 8 * idx, 8), 'little')
            if read(label, len(name)) != name:
                raise ValueError(f'highlight name preimage mismatch at {label:#x}')
            check(int(hl['dsid_properties'], 0) + idx * 4, pid)
            group = int(hl['property_groups'], 0) + ((pid >> 8) & 255) * 48
            first, count = struct.unpack('<HH', read(group + 24, 4))
            if (pid & 255) >= count:
                raise ValueError(f'highlight group preimage mismatch at {group + 24:#x}')
            entry = int(hl['property_entries'], 0) + (first + (pid & 255)) * 24
            check(entry, 9, 4, setting & 0xffffffff, setting >> 32)

    if original is not None:
        # Both tables: fourth fraction (+0x1e68/6c), unit 192, destination
        # at table+0x4c. Each call preimage must also target the stock scaler.
        for row in spec['routes']:
            if row['symbol'].startswith('fx_z63_highlight_'):
                check(int(row['site'], 0), int(row['before'], 0))
        check(sites['live'] - 20, 0xb95e6aa8, 0x910062c1, 0xb95e6ea9, 0x321a07e0, 0x290326c8)
        check(sites['shot'] - 24, 0xf94002c8, 0x910132a1, 0x321a07e0, 0xb95e6909, 0xb95e6d08, 0x2909a2a9)
        # Program: [x23] -> mode. Only enum 3 selects the fourth fraction.
        # Verify all paths through the join, including the writeback to x20+24.
        check(sites['prog'] - 108,
              0xf94002e8, 0x321f03eb, 0xb95e090a, 0xb9400109 | (offset // 4 << 10),
              0x7100155f, 0x1a8b314a, 0x71000d3f, 0xb9035aaa, 0x540000e0,
              0x7100093f, 0x54000100, 0x35000149, 0xb95e5509, 0xb95e5108,
              0x14000009, 0xb95e6d09, 0xb95e6908, 0x14000006, 0xb95e6509,
              0xb95e6108, 0x14000003, 0xb95e5d09, 0xb95e5908, 0xaa1403e1,
              0x321a07e0, 0xb3607d28, 0xf8018c28)
        check(rescale, 0x2a0003e8, 0x2a1f03e0, 0x7110011f, 0x5400024c, 0x3100051f,
              0x54000200, 0xb9400029, 0x2a1f03e0, 0x3100053f, 0x54000180, 0x7110013f,
              0x5400014c, 0x6b08013f, 0x54000061, 0x320003e0, 0xd65f03c0,
              0xb940042a, 0x320003e0, 0x1b087d4a, 0x1ac90d49, 0x29002428, 0xd65f03c0)
    return defines


def _z50ii_color_lut_defines(spec, original=None):
    """Bind plain BLs: five still JPEG calls of the encoder, two that show live view, eight that prepare a
    colour grade, two that read the Picture Control."""
    lut = spec['color_lut']
    # role -> prefix of the symbol, names of its routes
    roles = {
        'stock_encode': ('fx_z502_color_lut_encode', ('lut_main', 'lut_preview', 'lut_medium', 'lut_small', 'lut_main_alt')),
        'stock_show': ('fx_z502_color_lut_show', ('lut_live_again', 'lut_live')),
        **{f'grade_{step}': (f'fx_z502_lut_grade_{step}', names) for step, names in (
            ('live_1', ('grade_live_1',)), ('live_1b', ('grade_live_1b',)),
            ('live_2', ('grade_live_2',)), ('live_2b', ('grade_live_2b',)),
            ('photo_1', ('grade_front_1', 'grade_back_1')), ('photo_2', ('grade_front_2', 'grade_back_2')))},
        'base_front': ('fx_z502_lut_grade_base_front', ('grade_base_front',)),
        'base_back': ('fx_z502_lut_grade_base_back', ('grade_base_back',)),
    }
    stock = {role: int(lut['base' if role.startswith('base_') else role], 0) for role in roles}
    if any(at < BASE or at % 4 for at in stock.values()):
        raise ValueError('invalid color LUT function address')
    neutral = int(lut['neutral'], 0)
    if neutral < BASE or neutral % 4:
        raise ValueError('invalid address of the Neutral Picture Control')
    if original is not None:
        # number, name, twenty values that the camera reads
        at = neutral - BASE
        if original[at:at + 24] != struct.pack('<Q16s', 0x3c2, b'NEUTRAL') or max(
                struct.unpack('<20I', original[at + 28:at + 108])) > 255:
            raise ValueError('Neutral Picture Control mismatch')
    mode = int(lut['movie_mode'], 0)
    if 'grid' in spec and mode != int(spec['grid']['mode_addr'], 0):
        raise ValueError('color LUT movie mode differs from the one of the grid')
    by_symbol = {symbol: (role, names) for role, (symbol, names) in roles.items()}
    places = {role: {} for role in roles}
    for row in spec['routes']:
        if row['symbol'] not in by_symbol:
            continue
        role, names = by_symbol[row['symbol']]
        name, site, word = row.get('path'), int(row['site'], 0), int(row['before'], 0)
        if (name not in names or name in places[role]
                or site in [s for s, _ in places[role].values()] or site < BASE or site % 4
                or row['link'] is not True or row.get('call_gate')
                or not 0 <= word < 1 << 32 or branch(site, stock[role], True) != struct.pack('<I', word)):
            raise ValueError(f'invalid color LUT route at {site:#x}')
        if original is not None and original[site - BASE:site - BASE + 4] != struct.pack('<I', word):
            raise ValueError(f'color LUT preimage mismatch at {site:#x}')
        places[role][name] = (site, word)
    if any(len(places[role]) != len(names) for role, (_, names) in roles.items()):
        raise ValueError('incomplete color LUT routes')

    def table(*chosen):
        return ','.join(f'{{{site:#x},{word:#x}}}' for site, word in sorted(v for role in chosen for v in places[role].values()))

    grade = [role for role in roles if role.startswith('grade_')]
    return [f'Z502_LUT_STOCK_ENCODE={stock["stock_encode"]:#x}', f'Z502_LUT_PLACES={table("stock_encode")}',
            f'Z502_LUT_STOCK_SHOW={stock["stock_show"]:#x}', f'Z502_LUT_LIVE_PLACES={table("stock_show")}',
            *(f'Z502_{role.upper()}={stock[role]:#x}' for role in grade),
            f'Z502_GRADE_PLACES={table(*grade)}', f'Z502_GRADE_BASE={stock["base_front"]:#x}',
            f'Z502_GRADE_BASE_PLACES={table("base_front", "base_back")}', f'Z502_GRADE_NEUTRAL={neutral:#x}',
            f'Z502_GRADE_MOVIE={mode:#x}', 'FX_Z502_MS_COLOR_LUT=20u']


def _z50ii_wav_shutter_defines(spec, original=None):
    """Bind the sound slot table and stock sound settings from firmware tables and code."""
    wav = spec['wav_shutter']
    slots, stride = wav['slot_count'], wav['slot_stride']
    max_pcm, align = wav['max_pcm_bytes'], wav['dma_align']
    if (slots, stride, max_pcm, align) != (8, 16, 196608, 192):
        raise ValueError('unexpected wav shutter layout')
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    base, volume = int(wav['slot_base'], 0), int(wav['volume'], 0)
    if not (lo <= base <= hi - slots * stride and base % 32 == 0 and
            lo <= volume <= hi - 4 and volume % 4 == 0):
        raise ValueError('invalid wav shutter slot or volume address')
    accessor, vacc, play = (int(wav[k], 0) for k in ('slot_accessor', 'volume_accessor', 'play_fn'))
    if not all(BASE <= at and at % 4 == 0 for at in (accessor, vacc, play)):
        raise ValueError('invalid wav shutter code address')
    defines = [
        f'Z502_WAV_SLOT_BASE={base:#x}', f'Z502_WAV_SLOT_COUNT={slots}',
        f'Z502_WAV_SLOT_STRIDE={stride}', f'Z502_WAV_VOLUME_ADDR={volume:#x}',
        f'Z502_WAV_MAX_PCM={max_pcm}', f'Z502_WAV_DMA_ALIGN={align}',
        f'Z502_WAV_SLOT_ACCESSOR={accessor:#x}', f'Z502_WAV_VOLUME_ACCESSOR={vacc:#x}',
        f'Z502_WAV_PLAY_FN={play:#x}',
    ]
    settings = {}
    for role, macro in (('enable', 'ENABLE'), ('type', 'TYPE'), ('silent', 'SILENT')):
        meta = wav[role]
        setting, pid = int(meta['setting'], 0), int(meta['property'], 0)
        if not (lo <= setting <= hi - 4 and setting % 4 == 0 and 0 < pid < 1 << 28):
            raise ValueError(f'invalid wav shutter {role} property')
        settings[role] = (setting, pid)
        defines.append(f'Z502_WAV_{macro}_SETTING={setting:#x}')

    if original is not None:
        def read(at, size):
            if at < BASE or at + size > BASE + len(original):
                raise ValueError(f'wav shutter preimage mismatch at {at:#x}')
            return original[at - BASE:at - BASE + size]

        def check(at, *words):
            for i, word in enumerate(words):
                addr = at + 4 * i
                if read(addr, 4) != struct.pack('<I', word):
                    raise ValueError(f'wav shutter preimage mismatch at {addr:#x}')

        # Each setting: DSID property number -> group -> 24-byte record holding the RAM word.
        for setting, pid in settings.values():
            group = int(wav['property_groups'], 0) + ((pid >> 8) & 255) * 48
            first, count = struct.unpack('<HH', read(group + 24, 4))
            if (pid & 255) >= count:
                raise ValueError(f'wav shutter group preimage mismatch at {group + 24:#x}')
            entry = int(wav['property_entries'], 0) + (first + (pid & 255)) * 24
            check(entry, 9, 4, setting & 0xffffffff, setting >> 32)
        # Sound id -> slot descriptor getter: movz/movk of the slot base and of every slot,
        # sixteen bytes apart, then ldr x0,[x8]; ret. Each slot is the one the Port redirects.
        check(accessor, 0x7100681f, 0x54000148, 0xd2875609, 0xf2a87d49, 0xf2c00009, 0x2a0003e8,
              0xf2e00009, 0xaa1f03e0, 0xf8687928, 0xd61f0100, 0xd65f03c0)
        # The jump table reaches the slots in this order; together they are all eight.
        order = (0, 1, 2, 3, 4, 5, 7, 6)
        if sorted(order) != list(range(slots)):
            raise ValueError('wav shutter slot order')
        for i, slot in enumerate(order):
            addr = base + slot * stride
            words = [0xd2800008 | ((addr >> 0) & 0xffff) << 5,
                     0xf2a00008 | ((addr >> 16) & 0xffff) << 5,
                     0xf2c00008 | ((addr >> 32) & 0xffff) << 5,
                     0xf2e00008 | ((addr >> 48) & 0xffff) << 5]
            if i + 1 < slots:
                words.append(0x14000023 - 5 * i)
            check(accessor + 0x2c + 0x14 * i, *words)
        check(accessor + 0x2c + 0x14 * (slots - 1) + 16, 0xf9400100, 0xd65f03c0)
        # Shutter volume getter: movz/movk of the volume word, ldr w0,[x8]; ret.
        check(vacc, 0xd2800008 | ((volume >> 0) & 0xffff) << 5,
              0xf2a00008 | ((volume >> 16) & 0xffff) << 5,
              0xf2c00008 | ((volume >> 32) & 0xffff) << 5,
              0xf2e00008 | ((volume >> 48) & 0xffff) << 5, 0xb9400100, 0xd65f03c0)
        # Direct PCM shutter sound player (play_A): sound_id <= 25, table lookup, msg 0x04100030 submit.
        check(play, 0xaa0103e8, 0x7100641f, 0x54000248, 0xf81f0ffe, 0xd286a809, 0xf2a87d49,
              0xf2c00009, 0xf2e00009, 0xaa0803e2, 0xb860d921, 0x9400000c, 0xf84107fe, 0x36000100,
              0xd2804028, 0xf2a07448, 0xf2c00148, 0xf2e00008, 0x320003e0, 0x39000100, 0xd65f03c0,
              0x2a1f03e0, 0xd65f03c0)
    return defines


def _z50ii_rec_beep_defines(spec, original=None):
    """Bind StartMovieRec and audio slot-10/11 hooks, state words, and direct sound player."""
    rb = spec['rec_beep']
    start_routes = [r for r in spec['routes'] if r['symbol'] == 'fx_z502_rec_beep_start_cmd']
    ptr_routes = [r for r in spec['routes'] if r['symbol'] == 'fx_z502_rec_beep_slot_ptr']
    len_routes = [r for r in spec['routes'] if r['symbol'] == 'fx_z502_rec_beep_slot_len']
    if len(start_routes) != 1 or len(ptr_routes) != 1 or len(len_routes) != 2:
        raise ValueError('unexpected rec_beep route count')
    for row in (*start_routes, *ptr_routes, *len_routes):
        if not row.get('link') or row.get('call_gate'):
            raise ValueError('rec_beep routes must be direct link calls')

    def bl_word(site, target):
        return 0x94000000 | (((target - site) >> 2) & 0x03ffffff)

    cmd_fn = int(rb['movie_cmd_fn'], 0)
    slot_ptr_fn = int(rb['slot_ptr_fn'], 0)
    slot_len_fn = int(rb['slot_len_fn'], 0)
    for addr in (cmd_fn, slot_ptr_fn, slot_len_fn):
        if addr < BASE or addr % 4 != 0:
            raise ValueError(f'invalid rec_beep target function {addr:#x}')

    start_site, start_before = int(start_routes[0]['site'], 0), int(start_routes[0]['before'], 0)
    if start_site % 4 != 0 or start_before != bl_word(start_site, cmd_fn):
        raise ValueError('invalid rec_beep start route or movie_cmd_fn')
    ptr_site, ptr_before = int(ptr_routes[0]['site'], 0), int(ptr_routes[0]['before'], 0)
    if ptr_site % 4 != 0 or ptr_before != bl_word(ptr_site, slot_ptr_fn):
        raise ValueError('invalid rec_beep slot_ptr route')
    len_sorted = sorted((int(r['site'], 0), int(r['before'], 0)) for r in len_routes)
    len_open_site, len_open_before = len_sorted[0]
    len_dma_site, len_dma_before = len_sorted[1]
    if (len_open_site % 4 != 0 or len_dma_site % 4 != 0 or
            len_open_before != bl_word(len_open_site, slot_len_fn) or
            len_dma_before != bl_word(len_dma_site, slot_len_fn)):
        raise ValueError('invalid rec_beep slot_len routes')

    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    mv_state = int(rb['movie_rec_state'], 0)
    au_state = int(rb['audio_rec_state'], 0)
    busy_state = int(rb['audio_busy_state'], 0)
    vol_addr = int(rb['wav_volume'], 0)
    codec_state = int(rb['codec_state'], 0)
    lv_state = int(rb['lv_audio_state'], 0)
    lv_rec_state = int(rb['lv_audio_rec_state'], 0)
    for addr in (mv_state, au_state, busy_state, vol_addr,
                 codec_state, lv_state, lv_rec_state):
        if not (lo <= addr <= hi - 4 and addr % 4 == 0):
            raise ValueError(f'invalid rec_beep RAM address {addr:#x}')
    if lv_rec_state != lv_state + 4:
        raise ValueError('rec_beep lv_audio_rec_state must follow lv_audio_state')
    mv_acc = int(rb['movie_rec_accessor'], 0)
    au_acc = int(rb['audio_rec_accessor'], 0)
    busy_chk = int(rb['audio_busy_check'], 0)
    vol_acc = int(rb['wav_volume_accessor'], 0)
    play_fn = int(rb['play_fn'], 0)
    delay_fn = int(rb['task_delay_fn'], 0)
    codec_acc = int(rb['codec_state_accessor'], 0)
    lv_stop_impl = int(rb['lv_audio_stop_impl'], 0)
    lv_stop_fn = int(rb['lv_audio_stop_fn'], 0)
    lv_start_fn = int(rb['lv_audio_start_fn'], 0)
    max_pcm = int(rb['max_pcm_bytes'])
    dma_align = int(rb['dma_align'])
    for addr in (mv_acc, au_acc, busy_chk, vol_acc, play_fn, delay_fn,
                 codec_acc, lv_stop_impl, lv_stop_fn, lv_start_fn):
        if addr < BASE or addr % 4 != 0:
            raise ValueError(f'invalid rec_beep code address {addr:#x}')
    if delay_fn != int(TARGETS['z50ii-c103']['port']['TASK_DELAY']):
        raise ValueError('rec_beep task_delay_fn does not match Z50II TASK_DELAY')
    if max_pcm != 196608 or dma_align != 192:
        raise ValueError('invalid rec_beep PCM buffer limits')

    defines = [
        f'Z502_RECBEEP_START_SITE={start_site:#x}',
        f'Z502_RECBEEP_START_STOCK={start_before:#x}',
        f'Z502_RECBEEP_SLOT_PTR_SITE={ptr_site:#x}',
        f'Z502_RECBEEP_SLOT_PTR_STOCK={ptr_before:#x}',
        f'Z502_RECBEEP_SLOT_LEN_OPEN_SITE={len_open_site:#x}',
        f'Z502_RECBEEP_SLOT_LEN_OPEN_STOCK={len_open_before:#x}',
        f'Z502_RECBEEP_SLOT_LEN_DMA_SITE={len_dma_site:#x}',
        f'Z502_RECBEEP_SLOT_LEN_DMA_STOCK={len_dma_before:#x}',
        f'Z502_RECBEEP_MOVIE_CMD={cmd_fn:#x}',
        f'Z502_RECBEEP_SLOT_PTR_FN={slot_ptr_fn:#x}',
        f'Z502_RECBEEP_SLOT_LEN_FN={slot_len_fn:#x}',
        f'Z502_RECBEEP_MOVIE_STATE={mv_state:#x}',
        f'Z502_RECBEEP_AUDIO_REC_STATE={au_state:#x}',
        f'Z502_RECBEEP_AUDIO_BUSY_STATE={busy_state:#x}',
        f'Z502_RECBEEP_VOLUME_ADDR={vol_addr:#x}',
        f'Z502_RECBEEP_PLAY_FN={play_fn:#x}',
        f'Z502_RECBEEP_TASK_DELAY={delay_fn:#x}',
        f'Z502_RECBEEP_CODEC_STATE={codec_state:#x}',
        f'Z502_RECBEEP_LV_AUDIO_STATE={lv_state:#x}',
        f'Z502_RECBEEP_LV_AUDIO_REC={lv_rec_state:#x}',
        f'Z502_RECBEEP_LV_STOP_FN={lv_stop_fn:#x}',
        f'Z502_RECBEEP_LV_START_FN={lv_start_fn:#x}',
        f'Z502_RECBEEP_MAX_PCM={max_pcm}',
        f'Z502_RECBEEP_DMA_ALIGN={dma_align}',
    ]

    if original is not None:
        def read(at, size):
            if at < BASE or at + size > BASE + len(original):
                raise ValueError(f'rec_beep preimage mismatch at {at:#x}')
            return original[at - BASE:at - BASE + size]

        def check(at, *words):
            for i, word in enumerate(words):
                addr = at + 4 * i
                if read(addr, 4) != struct.pack('<I', word):
                    raise ValueError(f'rec_beep preimage mismatch at {addr:#x}')

        def mov64(rd, val):
            return (
                0xd2800000 | rd | (((val >> 0) & 0xffff) << 5),
                0xf2a00000 | rd | (((val >> 16) & 0xffff) << 5),
                0xf2c00000 | rd | (((val >> 32) & 0xffff) << 5),
                0xf2e00000 | rd | (((val >> 48) & 0xffff) << 5),
            )

        # MovieRecordApplicationService start: checks [movie_rec_state] == 0, then trace(7,0,0,0).
        check(start_site - 0x34, 0x36183553, *mov64(25, mv_state), 0xb9400328, 0x34000068,
              0x2a1f03f5, 0x1400019d, 0x32000be0, 0x2a1f03e1, 0x2a1f03e2, 0x2a1f03e3, start_before)
        # MovieRecordApplicationService start request reads [movie_rec_state].
        check(mv_acc, *mov64(8, mv_state), 0xb9400108, 0x35000168)
        # Trace function target (0x40ca3474).
        check(cmd_fn, 0xd293820b, 0xf2a05fcb, 0xf2c0014b, 0xf2e0000b, 0x2a0303e8, 0x2a0203e9,
              0x3940016b, 0x2a0103ea, 0x3400016b)
        # Audio movie-recording state getter loads [audio_rec_state].
        check(au_acc, *mov64(8, au_state), 0xb9400100, 0xd65f03c0)
        # WAV shutter/custom-chime volume getter loads [wav_volume].
        check(vol_acc, *mov64(8, vol_addr), 0xb9400100, 0xd65f03c0)
        # Audio task checks [audio_busy_state] == 0 and calls audio_rec_accessor() == 0.
        au_bl = bl_word(busy_chk + 0x20, au_acc)
        b0, b1, b2, b3 = mov64(21, busy_state)
        check(busy_chk, b0, 0xf9401408, b1, b2, b3, 0xf9400114, 0xb94002a9, 0x35000069, au_bl, 0x34000240)
        # Slot ptr & len lookup hook sites (non-loop playback path in 0x04100030).
        check(ptr_site, ptr_before)
        check(len_open_site, len_open_before)
        check(len_dma_site, len_dma_before)
        # Direct sound player (play_A): sound_id <= 25, table lookup, msg 0x04100030 submit.
        check(play_fn, 0xaa0103e8, 0x7100641f, 0x54000248, 0xf81f0ffe, 0xd286a809, 0xf2a87d49,
              0xf2c00009, 0xf2e00009, 0xaa0803e2, 0xb860d921, 0x9400000c, 0xf84107fe, 0x36000100,
              0xd2804028, 0xf2a07448, 0xf2c00148, 0xf2e00008, 0x320003e0, 0x39000100, 0xd65f03c0,
              0x2a1f03e0, 0xd65f03c0)
        # Audio codec state getter loads [codec_state].
        check(codec_acc, *mov64(8, codec_state), 0xb9400100, 0xd65f03c0)
        # Live-view audio stop queue wrapper (cmd 6, msg 0x04104006).
        check(lv_stop_fn, 0xaa0003e8, 0x528800c2, 0x72a08202, 0x321f07e0, 0xaa0803e1, 0x14000001,
              0xa9bd5bf7)
        # Live-view audio start queue wrapper (mode 0..2, msg 0x04104005).
        check(lv_start_fn, 0x7100081f, 0x54000128, 0xd2979408, 0xf2a87d48, 0xf2c00008, 0xf2e00008,
              0x528800a2, 0x72a08202, 0xb860d900, 0x14000002, 0xd65f03c0)
        # Live-view audio stop implementation loads [lv_audio_state] and [lv_audio_rec_state].
        m0, m1, m2, m3 = mov64(19, lv_state - 4)
        check(lv_stop_impl, 0xd10183ff, 0xa9057bf3, m0, 0xb9000fff, m1, m2, m3,
              0xb9400668, 0x34000568, 0xb9400a69)
    return defines

_RAW_PRECAPTURE_DEFINES = (
    ('mode_addr', 'Z502_PC_MODE_ADDR'), ('mode_c15', 'Z502_PC_MODE_C15'), ('mode_c30', 'Z502_PC_MODE_C30'),
    ('stock_mark', 'Z502_PC_STOCK_MARK'), ('stock_keep', 'Z502_PC_STOCK_KEEP'),
    ('stock_timer', 'Z502_PC_STOCK_TIMER'), ('stock_fill', 'Z502_PC_STOCK_FILL'),
    ('stock_pre_count', 'Z502_PC_STOCK_PRE_COUNT'),
    ('req_m_offset', 'Z502_PC_REQ_M_OFF'), ('req_q_offset', 'Z502_PC_REQ_Q_OFF'), ('req_view', 'Z502_PC_REQ_VIEW'),
    ('m_kind_ok', 'Z502_PC_M_KIND_OK'), ('m_q_offset', 'Z502_PC_M_Q_OFF'),
    ('m_qual_offset', 'Z502_PC_M_QUAL_OFF'), ('m_qual_raw', 'Z502_PC_M_QUAL_RAW'),
    ('m_qual_idle', 'Z502_PC_M_QUAL_IDLE'), ('m_tag_offset', 'Z502_PC_M_TAG_OFF'),
    ('m_tag_val', 'Z502_PC_M_TAG_VAL'), ('m_crop_offset', 'Z502_PC_M_CROP_OFF'),
    ('m_crop_val', 'Z502_PC_M_CROP_VAL'), ('m_sel_offset', 'Z502_PC_M_SEL_OFF'),
    ('m_sel_refuse', 'Z502_PC_M_SEL_REFUSE'), ('m_view', 'Z502_PC_M_VIEW'),
    ('r_e_offset', 'Z502_PC_R_E_OFF'), ('r_m_offset', 'Z502_PC_R_M_OFF'),
    ('r_s_offset', 'Z502_PC_R_S_OFF'), ('r_cnt_offset', 'Z502_PC_R_CNT_OFF'),
    ('r_rec_offset', 'Z502_PC_R_REC_OFF'), ('r_view', 'Z502_PC_R_VIEW'),
    ('rec_stride', 'Z502_PC_REC_STRIDE'), ('raw_member_id', 'Z502_PC_RAW_MEMBER_ID'),
    ('records_max', 'Z502_PC_RECORDS_MAX'), ('e_desc_offset', 'Z502_PC_E_DESC_OFF'),
    ('e_wh_offset', 'Z502_PC_E_WH_OFF'), ('e_payload_offset', 'Z502_PC_E_PAY_OFF'),
    ('e_view', 'Z502_PC_E_VIEW'), ('s_desc_offset', 'Z502_PC_S_DESC_OFF'),
    ('s_desc_bytes', 'Z502_PC_S_DESC_BYTES'), ('s_view', 'Z502_PC_S_VIEW'),
    ('jpeg_type', 'Z502_PC_JPEG_TYPE'), ('raw_writer_mode', 'Z502_PC_RAW_WRITER_MODE'),
    ('dim_max', 'Z502_PC_DIM_MAX'), ('cbr_num', 'Z502_PC_CBR_NUM'), ('cbr_den', 'Z502_PC_CBR_DEN'),
    ('cbr_align', 'Z502_PC_CBR_ALIGN'), ('ledger', 'Z502_PC_LEDGER'),
    ('ram_lo', 'Z502_PC_RAM_LO'), ('ram_hi', 'Z502_PC_RAM_HI'),
)


def _z50ii_raw_precapture_defines(spec, original=None):
    """Bind the 7 mark, keep, restore and 2 fill sites to the pre-release RAW still pipeline."""
    rp = spec.get('raw_precapture')
    keys = {key for key, _ in _RAW_PRECAPTURE_DEFINES} | {'s_preview_src', 's_preview_dst'}
    if not isinstance(rp, dict) or set(rp) != keys:
        raise ValueError('incomplete or unexpected raw_precapture block')
    v = {}
    for key, _ in _RAW_PRECAPTURE_DEFINES:
        raw = rp[key]
        if isinstance(raw, bool) or not isinstance(raw, (int, str)):
            raise ValueError(f'invalid raw_precapture value: {key}')
        v[key] = int(raw, 0) if isinstance(raw, str) else raw

    def words3(key):
        raw = rp[key]
        if not isinstance(raw, list) or len(raw) != 3:
            raise ValueError(f'invalid raw_precapture preview list: {key}')
        out = [int(x, 0) if isinstance(x, str) and not isinstance(x, bool) else x for x in raw]
        if any(isinstance(x, bool) or not isinstance(x, int) or x < 8 or x % 4 for x in out):
            raise ValueError(f'invalid raw_precapture preview offset: {key}')
        return out

    src, dst = words3('s_preview_src'), words3('s_preview_dst')
    profile = TARGETS['z50ii-c103']
    ram_lo, ram_hi = profile['ddr_range']
    base, end = BASE, BASE + profile['bytes']
    if (v['ram_lo'], v['ram_hi']) != (ram_lo, ram_hi) or not (ram_lo <= v['mode_addr'] <= ram_hi - 4 and v['mode_addr'] % 4 == 0):
        raise ValueError('invalid raw_precapture mode or RAM bounds')
    if not (0 < v['mode_c15'] <= 0xff and 0 < v['mode_c30'] <= 0xff and v['mode_c15'] != v['mode_c30']):
        raise ValueError('invalid raw_precapture release modes')
    stocks = [v[key] for key in ('stock_mark', 'stock_keep', 'stock_timer', 'stock_fill', 'stock_pre_count')]
    if len(set(stocks)) != len(stocks) or any(a < base or a > end - 4 or a % 4 for a in stocks):
        raise ValueError('invalid raw_precapture stock function')
    if not (40 <= v['ledger'] <= 256):
        raise ValueError('raw_precapture ledger must hold 40..256 frames')
    if not (1 <= v['records_max'] <= 64 and v['rec_stride'] >= 4 and v['rec_stride'] % 4 == 0 and
            v['r_rec_offset'] + v['records_max'] * v['rec_stride'] <= v['r_m_offset'] and
            v['r_rec_offset'] + v['records_max'] * v['rec_stride'] <= v['r_view']):
        raise ValueError('invalid raw_precapture record layout')
    if not (0 < v['dim_max'] <= 0xffff and v['cbr_num'] > 0 and v['cbr_den'] > 0 and
            0 <= v['cbr_align'] < 1 << 32 and v['cbr_align'] & 0x1ff == 0):
        raise ValueError('invalid raw_precapture dimension or capacity limits')
    if not (0 <= v['raw_member_id'] <= 15 and v['m_kind_ok'] > 0 and v['m_qual_raw'] != v['m_qual_idle'] and
            v['m_qual_raw'] < 16 and v['m_qual_idle'] < 16 and v['m_sel_refuse'] > 0 and v['m_tag_val'] > 0 and
            v['jpeg_type'] > 0 and v['raw_writer_mode'] > 0):
        raise ValueError('invalid raw_precapture constants')
    offsets = [v[key] for key, _ in _RAW_PRECAPTURE_DEFINES if key.endswith('_offset')] + [v['req_view'], v['m_view'], v['r_view'], v['e_view'], v['s_view']]
    if any(x < 0 or x % 4 for x in offsets) or v['req_q_offset'] != v['req_m_offset'] + 8 or v['req_view'] < v['req_q_offset'] + 8:
        raise ValueError('invalid raw_precapture request layout')
    if (v['m_view'] < max(v['m_qual_offset'] + 4, v['m_tag_offset'] + 4, v['m_crop_offset'] + 8, v['m_sel_offset'] + 4) or
            v['r_view'] < max(v['r_m_offset'] + 8, v['r_e_offset'] + 8, v['r_s_offset'] + 8, v['r_cnt_offset'] + 4) or
            v['e_view'] < max(v['e_desc_offset'] + 8, v['e_wh_offset'] + 4, v['e_payload_offset'] + 8) or
            v['s_view'] < max(v['s_desc_offset'] + v['s_desc_bytes'] + 3, max(src) + 0x14, max(dst) + 0x18) or
            v['s_desc_bytes'] < 28 or len(set(src)) != 3 or len(set(dst)) != 3 or dst != sorted(dst)):
        raise ValueError('invalid raw_precapture structure view')

    marks, keep, restore, fill, pre_count, sites = {}, [], [], [], [], set()
    for row in spec.get('routes', []):
        symbol = str(row.get('symbol', ''))
        if not symbol.startswith('fx_z502_precapture_'):
            continue
        site, word = int(row['site'], 0), int(row['before'], 0)
        if (row.get('link') is not True or row.get('call_gate') or site < base or site > end - 4 or site % 4
                or site in sites or not 0 <= word < 1 << 32):
            raise ValueError(f'invalid raw_precapture route at {site:#x}')
        sites.add(site)
        if symbol.startswith('fx_z502_precapture_mark_gate_'):
            suffix = symbol.removeprefix('fx_z502_precapture_mark_gate_')
            if not suffix.isdigit() or not 0 <= int(suffix) < 7 or int(suffix) in marks:
                raise ValueError(f'invalid raw_precapture mark route at {site:#x}')
            marks[int(suffix)] = row
            dest = v['stock_mark']
        elif symbol == 'fx_z502_precapture_keep_gate':
            keep.append(row); dest = v['stock_keep']
        elif symbol == 'fx_z502_precapture_restore_gate':
            restore.append(row); dest = v['stock_timer']
        elif symbol == 'fx_z502_precapture_fill_gate':
            fill.append(row); dest = v['stock_fill']
        elif symbol == 'fx_z502_precapture_pre_count_gate':
            pre_count.append(row); dest = v['stock_pre_count']
        else:
            raise ValueError(f'invalid raw_precapture route at {site:#x}')
        if branch(site, dest, True) != struct.pack('<I', word):
            raise ValueError(f'raw_precapture stock branch mismatch at {site:#x}')
    if (sorted(marks) != list(range(7)) or len(keep) != 1 or len(restore) != 1 or len(fill) != 2 or
            len(pre_count) != 2 or len(sites) != 13):
        raise ValueError('incomplete raw_precapture routes')
    fill.sort(key=lambda row: int(row['site'], 0))
    pre_count.sort(key=lambda row: int(row['site'], 0))

    defines = ['FX_Z502_RAW_PRECAPTURE=1']
    for i in range(7):
        defines.extend((f'Z502_PC_MARK_SITE_{i}={int(marks[i]["site"], 0):#x}',
                        f'Z502_PC_MARK_STOCK_{i}={int(marks[i]["before"], 0):#x}'))
    defines.extend((f'Z502_PC_KEEP_SITE={int(keep[0]["site"], 0):#x}', f'Z502_PC_KEEP_STOCK={int(keep[0]["before"], 0):#x}',
                    f'Z502_PC_RESTORE_SITE={int(restore[0]["site"], 0):#x}',
                    f'Z502_PC_RESTORE_STOCK={int(restore[0]["before"], 0):#x}'))
    for i, row in enumerate(fill):
        defines.extend((f'Z502_PC_FILL_SITE_{i}={int(row["site"], 0):#x}', f'Z502_PC_FILL_STOCK_{i}={int(row["before"], 0):#x}'))
    for i, row in enumerate(pre_count):
        defines.extend((f'Z502_PC_PRE_COUNT_SITE_{i}={int(row["site"], 0):#x}',
                        f'Z502_PC_PRE_COUNT_STOCK_{i}={int(row["before"], 0):#x}'))
    for i in range(3):
        defines.extend((f'Z502_PC_S_SRC_{i}={src[i]:#x}', f'Z502_PC_S_DST_{i}={dst[i]:#x}'))
    for key, macro in _RAW_PRECAPTURE_DEFINES:
        defines.append(f'{macro}={v[key]:#x}' if isinstance(rp[key], str) else f'{macro}={v[key]}')
    if original is None:
        return defines

    def read(at, size):
        if at < base or at + size > base + len(original):
            raise ValueError(f'raw_precapture preimage mismatch at {at:#x}')
        return original[at - base:at - base + size]

    def check(at, *want):
        for i, word in enumerate(want):
            addr = at + 4 * i
            if read(addr, 4) != struct.pack('<I', word):
                raise ValueError(f'raw_precapture preimage mismatch at {addr:#x}')

    for row in (*marks.values(), *keep, *restore, *fill, *pre_count):
        check(int(row['site'], 0), int(row['before'], 0))
    for i, checks in enumerate((
            ((-0x34, 0x910003e0), (-0x18, 0x91099108), (-4, 0xf90013e8), (4, 0x2f00e5e0)),
            ((-0x34, 0x910023e0), (-0x18, 0x91099108), (-4, 0xf90017e8)),
            ((-0x130, 0x910992d8), (-0x120, 0xf900abf8), (-0x14, 0x9104c3e0), (-4, 0xb90163f3)),
            ((-0x30, 0xf94037e8), (-0x2c, 0xa914dfe8), (-0x14, 0x9104c3e0), (-8, 0xb9000274), (-4, 0xb90163f4)),
            ((-0x94, 0x910992c9), (-0x78, 0xa9145be8), (-0x74, 0xf900abe9), (-8, 0x9104c3e0), (-4, 0xaa1603e2)),
            ((-0x30, 0x910992c8), (-0x28, 0x9104c3e0), (-0xc, 0xf900abe8), (-4, 0xb90163ea)),
            ((-0x6c, 0x910023e0), (-0x20, 0x91099109), (-0xc, 0xf90017e9), (4, 0xd29ebb89)))):
        site = int(marks[i]['site'], 0)
        for offset, word in checks:
            check(site + offset, word)
    ks, rs = int(keep[0]['site'], 0), int(restore[0]['site'], 0)
    check(ks - 0xc, 0xf972b268)
    check(ks - 8, 0xb5000088, 0xf942a2e0)
    check(ks + 4, 0xf902a2ff, 0x910003e0)
    check(rs + 4, 0x910023e0)
    for row, head in zip(fill, ((0x8b1b0e88, 0xf9425282, 0xaa1403e1, 0xf9425503, 0x2a0003f5),
                                (0x8b1c0e88, 0xf9425282, 0xaa1403e1, 0xf9426503, 0x2a0003f6))):
        site = int(row['site'], 0)
        check(site - 0x10, *head[:4])
        check(site + 4, head[4])
    for row, ctx in zip(pre_count, (((-8, 0xb9012b28), (-4, 0x97fcbb34), (4, 0xd28f4689)),
                                    ((-8, 0x320007e8), (-4, 0xb9012ac8), (4, 0xd28f4689)))):
        site = int(row['site'], 0)
        for offset, word in ctx:
            check(site + offset, word)
    check(v['stock_mark'], 0xd10103ff, 0xa9015bf7, 0xa90253f5, 0xa9037bf3, 0xaa0003f3, 0xd287db16, 0xf2a079d6, 0xb9400a68)
    check(v['stock_keep'], 0x17ffe47a, 0x7100041f)
    check(v['stock_timer'], 0xb201f3e8, 0xd53be029, 0xf2955568, 0x9bc87d28, 0xd344fd08, 0xf9000008, 0xd65f03c0)
    check(v['stock_fill'], 0xa9bc63f9, 0xa9015bf7, 0xa90253f5, 0xa9037bf3, 0xaa0103f5, 0xaa0403f3, 0xaa0303f6, 0xf942caa8)
    check(v['stock_pre_count'], 0xd28f4908, 0xf2a079c8, 0xf2c00148, 0xf2e00008, 0xb9400108, 0x51000d08, 0x71000d1f, 0x54000568)
    load = struct.unpack('<4I', read(v['stock_pre_count'], 16))
    mode = 0
    for i, word in enumerate(load):
        if ((word >> 29) & 3) != (2 if i == 0 else 3) or ((word >> 21) & 3) != i or (word & 31) != 8:
            raise ValueError(f'raw_precapture mode load differs at {v["stock_pre_count"]:#x}')
        mode |= ((word >> 5) & 0xffff) << (16 * i)
    if mode != v['mode_addr']:
        raise ValueError('raw_precapture mode address differs from the stock frame count table')
    return defines


def _z50ii_h265_quality_defines(spec, original=None):
    """Pin Z50II C 1.03 H.265 rate table, row-copy tail route, callers, and HEVC L6.1 caps."""
    hq = spec['h265_quality']
    routes = [r for r in spec['routes'] if r['symbol'] == 'fx_z502_h265_copy_row']
    if len(routes) != 1 or routes[0].get('link') is not False or routes[0].get('call_gate'):
        raise ValueError('invalid h265_quality route')
    site, before = int(routes[0]['site'], 0), int(routes[0]['before'], 0)
    stock_memcpy = int(hq['stock_memcpy'], 0)
    b_word = 0x14000000 | (((stock_memcpy - site) >> 2) & 0x03ffffff)
    if site % 4 != 0 or before != b_word:
        raise ValueError('invalid h265_quality tail-call site or stock_memcpy')
    table = int(hq['rate_table'], 0)
    rows, row_bytes, rate_off = int(hq['rate_rows']), int(hq['row_bytes']), int(hq['rate_offset'])
    buf_call = int(hq['buffer_call'], 0)
    enc_call = int(hq['encoder_call'], 0)
    bps_call = int(hq['get_bps_call'], 0)
    enc_state = int(hq['enc_state'], 0)
    mv_state = int(hq['movie_rec_state'], 0)
    max_bps, min_bps = int(hq['max_table_bps']), int(hq['min_table_bps'])
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    if (rows != 61 or row_bytes != 36 or rate_off != 28 or max_bps != 480000000 or min_bps != 10000000
            or not (lo <= enc_state <= hi - 4 and enc_state % 4 == 0)
            or not (lo <= mv_state <= hi - 4 and mv_state % 4 == 0)):
        raise ValueError('invalid h265_quality parameters')
    evidence = (
        (0x428c0358, 2196, 'b6e4484f50bcab513aad735bf3832143198ce2668dc311ed639f4eebfb7f96c7'),
        (0x402fb068, 40, '425c622e979e5e912aceec366109ac4286c3b8177b9431a798d81e265c5a5b36'),
        (0x402fbd24, 20, 'bea43c6459a9d2fc26c67e9e6313151b9c5ac8a202caa8ab416f01f7297fa26f'),
        (0x402fc4cc, 24, '3292e7efc255cb8a07ddcd8a96784086549197cf284b8e8691116d613b02b2e3'),
        (0x402fead4, 24, '1d4a281a6a9a43f95c2cadcc0270cd37b46001266a7ac75afce948f59cf36ff3'),
        (0x402fc490, 28, 'ce331a504b99c193fa4e69284071378dfce1965e1c4cb1fc9d867a99b9c92a68'),
        (0x402fd250, 24, 'b45e8f20a4474dd5df178b4771ea6c22ae8aa43fc11c9ceca7cfa3eabb84dc0a'),
        (0x40c33368, 20, '5cfe9a1e26fbef22002e176792f19d2288671e407ce1de09c4bf3db2564df01c'),
        (0x40c333b4, 16, 'ec30a65046d7609e3ffe2412e7158b78d14867044c2ecf68c02a099159c7c56d'),
        (0x40c33c90, 20, 'b82205c5f2a1f3259065596cc226d7f2c02f0478aac6ae75be3b2693dcf2055c'),
        (0x40f6ea1c, 24, '70efd67fad4acfb82ac76dbc0f535b0ff6a919f5289949717e87b08298fad458'),
        (0x40f6eb20, 56, 'c7566f0bf60fe0e689a43f3a1fad48823d5bf5942670ca6f2b103b5d69d6e9e2'),
    )
    if original is not None:
        for addr, length, digest in evidence:
            if hashlib.sha256(original[addr - BASE:addr - BASE + length]).hexdigest() != digest:
                raise ValueError(f'h265_quality preimage mismatch at {addr:#x}')
    return [
        f'Z502_H265_COPY_SITE={site:#x}',
        f'Z502_H265_COPY_STOCK={before:#x}',
        f'Z502_H265_STOCK_MEMCPY={stock_memcpy:#x}',
        f'Z502_H265_RATE_TABLE={table:#x}',
        f'Z502_H265_RATE_ROWS={rows}',
        f'Z502_H265_BUFFER_RET={buf_call + 4:#x}',
        f'Z502_H265_ENCODER_RET={enc_call + 4:#x}',
        f'Z502_H265_GETBPS_RET={bps_call + 4:#x}',
        f'Z502_H265_ENC_STATE={enc_state:#x}',
        f'Z502_H265_MOVIE_STATE={mv_state:#x}',
        f'Z502_H265_MAX_TABLE_BPS={max_bps}u',
        f'Z502_H265_MIN_TABLE_BPS={min_bps}u',
    ]


def _z50ii_af_models_defines(spec, original=None):
    """Validate camera.af.models v2 IPU pool/lock preimages and 5 stock ROM PCNNP slots."""
    def num(value):
        return value if isinstance(value, int) else int(value, 0)

    am = spec.get('af_models')
    if not isinstance(am, dict):
        raise ValueError('missing af_models block')
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    image_end = BASE + TARGETS['z50ii-c103']['bytes']
    ipu = am.get('ipu')
    if not isinstance(ipu, dict):
        raise ValueError('missing af_models.ipu')

    def addr(key, align, base, end, table=ipu):
        value = num(table[key])
        if value < base or value >= end or value % align:
            raise ValueError(f'invalid af_models address {key}={value:#x}')
        return value

    pool_ptr = addr('pool_ptr', 8, lo, hi)
    desc_ptr = addr('desc_ptr', 8, lo, hi)
    load_cnt = addr('load_cnt', 4, lo, hi)
    mtx = addr('mtx', 4, lo, hi)
    pool_bytes, pool_lo, pool_hi = (num(ipu[k]) for k in ('pool_bytes', 'pool_lo', 'pool_hi'))
    if (pool_bytes != 0x134c000 or pool_lo < lo or pool_hi > hi or pool_hi <= pool_lo
            or pool_bytes > pool_hi - pool_lo or num(ipu['min_load']) != 15):
        raise ValueError('unexpected af_models pool layout')
    desc = tuple(num(ipu[k]) for k in ('desc_bytes', 'desc_ent_tbl', 'desc_pcnnp_off',
                                       'desc_ent_cnt', 'desc_layout_end'))
    if desc != (0xa0, 0x78, 0x80, 0x88, 0x98):
        raise ValueError('unexpected af_models descriptor layout')
    entry = tuple(num(ipu[k]) for k in ('entry_bytes', 'entry_id_off', 'entry_sub_off',
                                        'entry_rel_off', 'entry_span_off'))
    if entry != (16, 0, 4, 8, 12) or num(ipu['min_entries']) != 10 or num(ipu['max_entries']) != 32:
        raise ValueError('unexpected af_models entry layout')
    code = {k: addr(k, 4, BASE, image_end) for k in ('heap_alloc', 'heap_free', 'heap_largest', 'lock_try', 'lock_unlock')}
    funcs = TARGETS['z50ii-c103']['functions']
    if code['heap_alloc'] != funcs['rtos.memory.allocate'] or code['heap_free'] != funcs['rtos.memory.release']:
        raise ValueError('af_models heap helpers differ from target profile')
    blocks = ipu.get('preimage') or []
    if not blocks:
        raise ValueError('missing af_models preimage')
    seen = set()
    for block in blocks:
        site = num(block['site'])
        words = [num(w) for w in block['words']]
        if not words or not (BASE <= site < image_end) or site % 4 or any(not 0 <= w < (1 << 32) for w in words):
            raise ValueError(f'invalid af_models preimage block at {site:#x}')
        span = range(site, site + 4 * len(words), 4)
        if any(at in seen for at in span):
            raise ValueError(f'overlapping af_models preimage at {site:#x}')
        seen.update(span)
        if original is not None:
            for i, word in enumerate(words):
                at = site + 4 * i
                if original[at - BASE:at - BASE + 4] != struct.pack('<I', word):
                    raise ValueError(f'af_models preimage mismatch at {at:#x}')
    if code['lock_try'] not in seen or code['lock_unlock'] not in seen:
        raise ValueError('af_models lock preimage missing')

    lim = am.get('limits')
    if not isinstance(lim, dict):
        raise ValueError('missing af_models.limits')
    chunk, rchunk, fchunk = (num(lim[k]) for k in ('chunk_bytes', 'readback_chunk', 'flush_chunk'))
    ltimeout, btimeout = (num(lim[k]) for k in ('lock_timeout_ms', 'busy_timeout_ms'))
    if (not 4096 <= chunk <= 262144 or not 4096 <= rchunk <= 524288
            or not 4096 <= fchunk <= 262144 or not 100 <= ltimeout <= 10000 or not 1000 <= btimeout <= 60000):
        raise ValueError('invalid af_models limits')

    dirs = am.get('dirs')
    if not isinstance(dirs, list) or len(dirs) != 2 or any(not isinstance(d, str) or not d for d in dirs):
        raise ValueError('invalid af_models.dirs')
    stock = am.get('stock')
    if not isinstance(stock, list) or len(stock) != 5:
        raise ValueError('af_models.stock must describe 5 IPU slots')

    defines = [
        'FX_Z502_AF_MODELS=1',
        f'Z502_AFM_POOL_PTR={pool_ptr:#x}ULL', f'Z502_AFM_DESC_PTR={desc_ptr:#x}ULL',
        f'Z502_AFM_LOAD_CNT={load_cnt:#x}ULL', f'Z502_AFM_MTX={mtx:#x}ULL',
        f'Z502_AFM_POOL_BYTES={pool_bytes:#x}ULL', f'Z502_AFM_POOL_LO={pool_lo:#x}ULL',
        f'Z502_AFM_POOL_HI={pool_hi:#x}ULL', f'Z502_AFM_MIN_LOAD={num(ipu["min_load"])}u',
        f'Z502_AFM_DESC_BYTES={desc[0]:#x}u', f'Z502_AFM_DESC_ENT_TBL={desc[1]:#x}u',
        f'Z502_AFM_DESC_PCNNP_OFF={desc[2]:#x}u', f'Z502_AFM_DESC_ENT_CNT={desc[3]:#x}u',
        f'Z502_AFM_DESC_LAYOUT_END={desc[4]:#x}u', f'Z502_AFM_MIN_ENTRIES={num(ipu["min_entries"])}u',
        f'Z502_AFM_MAX_ENTRIES={num(ipu["max_entries"])}u', f'Z502_AFM_ENTRY_BYTES={entry[0]}u',
        f'Z502_AFM_ENTRY_ID_OFF={entry[1]}u', f'Z502_AFM_ENTRY_SUB_OFF={entry[2]}u',
        f'Z502_AFM_ENTRY_REL_OFF={entry[3]}u', f'Z502_AFM_ENTRY_SPAN_OFF={entry[4]}u',
        f'Z502_AFM_HEAP_ALLOC_FN={code["heap_alloc"]:#x}ULL',
        f'Z502_AFM_HEAP_FREE_FN={code["heap_free"]:#x}ULL',
        f'Z502_AFM_HEAP_LARGEST_FN={code["heap_largest"]:#x}ULL',
        f'Z502_AFM_LOCK_TRY_FN={code["lock_try"]:#x}ULL',
        f'Z502_AFM_LOCK_UNLOCK_FN={code["lock_unlock"]:#x}ULL',
        f'Z502_AFM_CHUNK={chunk}u', f'Z502_AFM_READBACK_CHUNK={rchunk}u',
        f'Z502_AFM_FLUSH_CHUNK={fchunk}u', f'Z502_AFM_LOCK_TIMEOUT_MS={ltimeout}u',
        f'Z502_AFM_BUSY_TIMEOUT_MS={btimeout}u',
        f'Z502_AFM_DIR_COUNT={len(dirs)}u',
        f'Z502_AFM_DIR_0={json.dumps(dirs[0])}', f'Z502_AFM_DIR_1={json.dumps(dirs[1])}',
        f'Z502_AFM_STOCK_COUNT={len(stock)}u',
    ]
    seen_geom = set()
    for i, row in enumerate(stock):
        slot, mid = num(row['slot']), num(row['model_id'])
        rom = addr('rom_va', 16, BASE, image_end, row)
        hoff, plen, crc = num(row['hoff']), num(row['plen']), num(row['stock_crc'])
        head = bytes.fromhex(row['cmd_head'])
        if slot != i or hoff < 0x28 or plen <= 0 or rom + hoff + plen > image_end or len(head) != 16:
            raise ValueError(f'invalid af_models stock slot {i}')
        if (hoff, plen) in seen_geom:
            raise ValueError(f'duplicate af_models slot geometry ({hoff:#x}, {plen:#x})')
        seen_geom.add((hoff, plen))
        if original is not None:
            off = rom - BASE
            if (original[off:off + 8] != b'PCNNP\x00\x00\x00'
                    or struct.unpack_from('<I', original, off + 0x18)[0] != hoff
                    or struct.unpack_from('<I', original, off + 0x20)[0] != plen):
                raise ValueError(f'af_models stock ROM header mismatch at {rom:#x}')
            pay = original[off + hoff:off + hoff + plen]
            if (zlib.crc32(pay) & 0xffffffff) != crc or pay[:16] != head:
                raise ValueError(f'af_models stock ROM payload mismatch at {rom:#x}')
        w = struct.unpack('<4I', head)
        defines.extend([
            f'Z502_AFM_STOCK_{i}_SLOT={slot}u', f'Z502_AFM_STOCK_{i}_MODEL_ID={mid}u',
            f'Z502_AFM_STOCK_{i}_ROM_VA={rom:#x}ULL', f'Z502_AFM_STOCK_{i}_HOFF={hoff:#x}u',
            f'Z502_AFM_STOCK_{i}_PLEN={plen:#x}u', f'Z502_AFM_STOCK_{i}_CRC={crc:#x}u',
            f'Z502_AFM_STOCK_{i}_CMD0={w[0]:#x}u', f'Z502_AFM_STOCK_{i}_CMD1={w[1]:#x}u',
            f'Z502_AFM_STOCK_{i}_CMD2={w[2]:#x}u', f'Z502_AFM_STOCK_{i}_CMD3={w[3]:#x}u',
        ])
    return defines


def _z50ii_display_scene_defines(spec, original=None):
    """Only C1.03 has been characterized. Pin both the parameter set and its stock evidence."""
    ds = spec.get('display_scene', {})
    route = [r for r in spec['routes'] if r['symbol'].startswith('fx_z63_layer_switch')]
    if route != [{'site': '0x402b5b04', 'before': '0xf9400408', 'link': False,
                  'symbol': 'fx_z63_layer_switch_gate'}] or route[0]['link'] is not False:
        raise ValueError('invalid display scene gate')
    values = {
        'rear': 0x15484000, 'front': 0x15480000, 'bus': 0x400000000,
        'dram_min': 0xa00000000, 'dram_max': 0xa40000000, 'control': 0x1280,
        'width': 1024, 'height': 768, 'colour_stride': 2048, 'alpha_stride': 1024, 'format': 6,
        'shooting_screen': 0xa03400044, 'pipe_state': 0xa03400010, 'lv_window': 0xa03365d50,
        'windows': 0x448c24d8, 'shapes': 5, 'outputs': 3, 'lcd': 1,
    }
    if set(ds) != set(values) or any(type(v) not in (int, str) or int(str(v), 0) != values[k]
                                      for k, v in ds.items()):
        raise ValueError('invalid Z50II display scene profile')
    # Fingerprint complete instruction sequences and table entries, including unused shapes.
    evidence = (
        (0x402b5b04, 72, '9916f1afc8a3f432fe4d34be5d2dfa0925f4da449e3d8b429d458de4d80e4dad'),  # x0 descriptor, w1 layer selector, switch requests at +3684/+2684
        (0x402cb964, 12, '214de0c52b66a558d7904f863ac3593d891df3ea40969e83ef877e553fed3c38'),  # rear caller
        (0x402d9b84, 12, 'd1bfb3ff03d9c52b1b5add964f83790370e821326400b784141ce971064001f4'),  # second caller
        (0x402b36a4, 64, 'b70394ca4bc43a7cef3ab6a736c76d13c3d3372f5a62217700fbafdba540ecf9'),  # 36-bit slot address read
        (0x402b29dc, 24, '579a841a94bb34f31121355d5564ae68ef3c0acfe5c74ae3f39938391b9f21c1'),  # output control at +1280
        (0x449b6440, 8, '7a4e80cfa054e8e2ed005b55ea3006ada6cdabfee04f7f71819726f6371042b6'),  # front controller
        (0x449b6478, 8, '7acd7ee178db5a6a1a24f3eb10d50476cb8516b34cd73ed483f945235fe5bd30'),  # rear controller
        (0x41150614, 48, '470727f031ead3c0e9d5305232e676c87b9a2b93a013504e9229a5480cd4d7ba'),  # CPU to DMA and DMA to CPU (+/- 16 GiB)
        (0x402b56bc, 100, '10fa16d1775e5097195027f15982ac83d1d76f0977eac6b3b3a961fb2e6592c8'),  # slot size, A8 address, colour and alpha strides
        (0x402b5c38, 12, '0c05beadaf0935eb7c8fbc1144a1c5354aabefefded25809feec2e3ac7947e2d'),  # format and canvas size writes
        (0x40cc11e4, 20, 'b2970b0274c6555cc1181d41eec36bf4fb532debf63fc22dc5bde43186e6d219'),  # DDR base getter
        (0x403f9d3c, 52, '7b51cfb26f2917960924e608c668cdd439fedc654658bb0150aa39200f5aa1a7'),  # shooting surface selector
        (0x403fc7d0, 32, '0bf115cc4dce41a00a789773cdf460907979bc2a4dc07dbfb507b7618a27ce61'),  # display state
        (0x40385774, 20, 'd551f6e1850317943164d5a4a1d8348058af9888512a941b2076d88533d5d352'),  # rear layout object
        (0x40385ad4, 16, '1c58d0bfd40c98cd971dc9a50014d0508d41386e91a227135764ff9fa4f38c55'),  # layout copy including picture at +16
        (0x41151edc, 88, '846b8017262b0aba99312eb4f75577704c796dd49267b4359e0f4953bcb7b407'),  # window selection, 40 bytes per output, 8 per shape
        (0x448c24d8, 120, '89685f3e6d32df0e23c1cce8b6c74e1ffb6d23a0e885fefd7fd29d4a377733ae'),  # three output groups, including LCD and reduced view
    )
    if original is not None:
        for address, length, digest in evidence:
            data = original[address - BASE:address - BASE + length]
            if hashlib.sha256(data).hexdigest() != digest:
                raise ValueError(f'display scene preimage mismatch at {address:#x}')
    site = int(route[0]['site'], 0)
    return [f'Z63_DS_{k.upper()}={v:#x}' for k, v in values.items()] + [
        f'Z63_LAYER_SWITCH_SITE={site:#x}', f'Z63_LAYER_SWITCH_RESUME={site + 4:#x}',
        'Z63_LAYER_SWITCH_STOCK=' + route[0]['before'], 'DS_CLIENTS=4', 'DS_NO_STABILIZER=1']


def _z50ii_imenu_row_defines(spec, original=None):
    """Bind the third row of the photo i menu: key lookup, drawing of the two rows, and what they work with."""
    row = spec['imenu_row']
    routes = {r['symbol']: r for r in spec['routes'] if r['symbol'].startswith('fx_z502_imenu_')}
    if len([r for r in spec['routes'] if r['symbol'].startswith('fx_z502_imenu_')]) != 3 or \
            set(routes) != {'fx_z502_imenu_key', 'fx_z502_imenu_draw', 'fx_z502_imenu_event'}:
        raise ValueError('unexpected i menu row routes')
    values = {
        'key_fn': 0x4045afdc, 'draw_fn': 0x404d9ce4, 'widget_fn': 0x403a44e0, 'mark_fn': 0x403ff3a4,
        'text_fn': 0x403ff35c, 'surface_fn': 0x4039de18, 'state': 0xa02841f20, 'cursor': 0xa0344b4d8,
        'widgets': 0xa0344b0e0, 'surface': 0xa0344b0a8, 'surface_fixed': 0xa0344b0d0,
        'event_fn': 0x403e5bf4, 'event': 0xa033414c8, 'mode': 0xa0343dc48, 'movie': 0xa03413bd8,
        'page_stack': 0xa033f8e18, 'screen': 0x59, 'page': 0x668, 'page_lcd': 0x61d,
        'lcd_width': 720, 'lcd_height': 480,
    }
    if set(row) != set(values) or any(type(v) not in (int, str) or int(str(v), 0) != values[k] for k, v in row.items()):
        raise ValueError('invalid i menu row profile')
    defines = [f'Z502_IMENU_{k.upper()}={v:#x}' for k, v in values.items()]
    for name, site, target in (('KEY', 0x40457f40, values['key_fn']), ('DRAW', 0x404d9b3c, values['draw_fn']),
                               ('EVENT', 0x4040bf20, values['event_fn'])):
        r = routes['fx_z502_imenu_' + name.lower()]
        word = 0x94000000 | (((target - site) >> 2) & 0x03ffffff)
        if int(r['site'], 0) != site or int(r['before'], 0) != word or not r.get('link') or r.get('call_gate'):
            raise ValueError(f'invalid i menu row route {name}')
        defines += [f'Z502_IMENU_{name}_SITE={site:#x}', f'Z502_IMENU_{name}_STOCK={word:#x}']
    evidence = (
        (0x40457f08, 68, '0c2ed2ace17d00b3cba29437912918bddbeef185c35ab7873c4c0d78faa2b8d8'),  # state and event of this call, and where the answer goes
        (0x4045afdc, 172, 'f3363a830078269992155cf53237392212db46c2070f8a2b5105c932bb25bfda'),  # looks a key up in the table of the state and calls its function
        (0x43956e70, 464, '7aeebb67abee0f8320cf2fb172d843d1a100cfd3e742304bf48306c8c601db49'),  # keys of the photo i menu
        (0x404d6160, 316, '239d8945a824988d0dc4a7d7e0e6d41fb4734d5e282cefb1d9ea2b7a6f7aac09'),  # the arrow keys move between twelve cells, two rows
        (0x404d9abc, 140, '72ce230c39fdb6bbfb83d5c5bcb692f82ab0951fade26a77379306e045ed05cb'),  # draws the i menu
        (0x404d9ce4, 884, '258ed2dd6aa623986f143ed303b02e0486df0b98a558428e1df3111f8fabd920'),  # draws the two rows: marks the cell, title from its record
        (0x404e2d18, 1132, '08a5f1ac1f343ac8bdc129f5ff96eccb12006e1336d506601b66b607de9e2fe4'),  # title: number of its text
        (0x404e90f4, 132, 'ca682e06b37c7833050526a9be3fc410f1d79dc325c4cd849135f99fa0a3a1ce'),  # which cell
        (0x403a44e0, 56, 'bbb90ed29d08e1200efabcf50e4a5b115d9ce45d737de4417d710f20022beaf9'),  # widget by number
        (0x403ff35c, 20, '682330af60029eb5b40e016ba4c01b5e2575115956cc76df2451f8a5b1246883'),  # text of a widget
        (0x403ff3a4, 16, '840d9dd2f1a325927aacb412d2b59c8f8a7eacba908014007b1710336801de47'),  # mark of a widget
        (0x4032f010, 176, '453da140480b3ac69cf03ed800a5cd046df40257bca429fa04c404e70b0a3792'),  # sets the text number
        (0x4032f214, 44, 'fec2023bf38545a1cd5ad43eac39cae1f1e7f328296fbb8a456844b898d44854'),  # sets the mark
        (0x4039de18, 36, 'dce0ca0b213c8f7417b240c0f30326fba285fd049251149afa44e08710ee18da'),  # which surface
        (0x403e3464, 44, 'df23de132c1d6509de475dd9837eba623af8a03103fb6dee8da0922236e0e0a9'),  # page on top
        (0x403f27b8, 44, 'f348ab6034fdce143ed13186dedf135e24c714c628e6200c31ec5b6e77e5741b'),  # last entry of a stack
        (0x404fa9f8, 148, '31a92d03f435a37578e11230d073eb6408abc9c00d2e279264929eacd39e8604'),  # which table of pages: viewfinder or rear screen
        (0x4040bee0, 220, 'd315505ccad209f73b2673b87630938db7027ba0a2059de425c7247db1c2a259'),  # gives a new event of the keys to everything that looks at them
        (0x403e5bf4, 16, '065af3c5bf383b26b3ed9e38f3353c899bfa6f7923381b115cd44a27edf88662'),  # the first of these: three words of what is pressed now
        (0x40d29428, 28, '7a44c8a4233eac16e924113f7d6d3f23bcc105e012ef15ea80076a6177c0e1f0'),  # a word of an event: now, before, changed, pressed, released
        (0x40d29824, 72, '4ce245d2a4b70125ec8b36364c0e52b52c3e7a7e9d1fb7f2df1996966449bd91'),  # makes the event; what was pressed before is kept elsewhere
        (0x4046ce4c, 24, 'b8ba54fbdaed1e5f90fd9425f5b80cfe2079b16af6fd7a4e504b19a6d8a606a7'),  # 0: the shooting screen has the keys
        (0x429cae8c, 8, '9b93a45bacba78324261585d594ad2bf5a95d64d089b2083339540dafd6f7c6c'),  # the i menu's page on the rear screen
        (0x429cb27c, 8, '129bba3ba7f3514d9b4e6e1d8cb9af1e27d791093f18359db255b10d0ebedbf5'),  # the i menu's page in the viewfinder
    )
    if original is not None:
        for address, length, digest in evidence:
            data = original[address - BASE:address - BASE + length]
            if hashlib.sha256(data).hexdigest() != digest:
                raise ValueError(f'i menu row preimage mismatch at {address:#x}')
    return defines


def _z50ii_battery_hud_defines(spec, original=None):
    """Bind native PNG battery-capsule icon lookup and HUD icon draw sites."""
    cfg = spec['battery_hud']
    values = {
        'icon_lookup_fn': 0x40337070,
        'hud_icon_draw_fn': 0x4041f6c4,
        'batt_mv_addr': 0xa03caf3ec,
    }
    if set(cfg) != set(values) or any(type(v) not in (int, str) or int(str(v), 0) != values[k] for k, v in cfg.items()):
        raise ValueError('invalid battery_hud profile')
    routes = [r for r in spec['routes'] if r['symbol'].startswith('fx_z502_batt_')]
    expected = {
        0x40326970: ('fx_z502_batt_icon_lookup', values['icon_lookup_fn']),
        0x403343e0: ('fx_z502_batt_icon_lookup', values['icon_lookup_fn']),
        0x404241b0: ('fx_z502_batt_hud_icon_draw', values['hud_icon_draw_fn']),
        0x404243a8: ('fx_z502_batt_hud_icon_draw', values['hud_icon_draw_fn']),
        0x40424594: ('fx_z502_batt_hud_icon_draw', values['hud_icon_draw_fn']),
        0x40424740: ('fx_z502_batt_hud_icon_draw', values['hud_icon_draw_fn']),
    }
    if len(routes) != len(expected):
        raise ValueError('unexpected battery_hud route count')
    seen = set()
    for r in routes:
        site = int(r['site'], 0)
        if site not in expected or site in seen:
            raise ValueError(f'unexpected battery_hud site {site:#x}')
        seen.add(site)
        sym, target = expected[site]
        word = 0x94000000 | (((target - site) >> 2) & 0x03ffffff)
        if r['symbol'] != sym or int(r['before'], 0) != word or not r.get('link') or r.get('call_gate'):
            raise ValueError(f'invalid battery_hud route at {site:#x}')
        if original is not None and original[site - BASE:site - BASE + 4] != word.to_bytes(4, 'little'):
            raise ValueError(f'battery_hud preimage mismatch at {site:#x}')
    return [
        f'Z502_BATT_ICON_LOOKUP_FN=UINT64_C({values["icon_lookup_fn"]:#x})',
        f'Z502_BATT_HUD_DRAW_FN=UINT64_C({values["hud_icon_draw_fn"]:#x})',
        f'Z502_BATT_MV_ADDR=UINT64_C({values["batt_mv_addr"]:#x})',
    ]


def _z50ii_gyro_defines(spec, original=None):
    """Bind ICM-42605 200 Hz gyroscope hooks and hardware-verified I2C/card/movie anchors."""
    cfg = spec['gyro']
    ram_keys = ('imu_i2c_handle', 'imu_is_icm', 'movie_rec_state')
    code_keys = (
        'imu_stock_read', 'imu_write_reg', 'i2c_lock', 'i2c_xfer', 'i2c_unlock',
        'file_dispatch', 'card_open', 'card_creat', 'card_read', 'card_write',
        'card_close', 'card_seek64', 'card_unlink', 'tkhd_writer',
    )
    if set(cfg) != set(ram_keys) | set(code_keys):
        raise ValueError('invalid gyro profile keys')
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    vals = {k: int(str(cfg[k]), 0) for k in cfg}
    for k in ram_keys:
        if not (lo <= vals[k] <= hi - 4):
            raise ValueError(f'invalid gyro RAM address {k}={vals[k]:#x}')
    for k in code_keys:
        if vals[k] < BASE or vals[k] % 4 != 0:
            raise ValueError(f'invalid gyro code address {k}={vals[k]:#x}')

    routes = [r for r in spec['routes'] if r['symbol'].startswith('fx_z502_gyro_')]
    expected = {
        0x40c8b450: ('fx_z502_gyro_imu_poll', vals['imu_stock_read']),
        0x402e2ca8: ('fx_z502_gyro_file_open', vals['file_dispatch']),
        0x402e2f58: ('fx_z502_gyro_file_open', vals['file_dispatch']),
        0x40cf1060: ('fx_z502_gyro_movie_stop', vals['tkhd_writer']),
    }
    if len(routes) != len(expected):
        raise ValueError('unexpected gyro route count')
    seen = set()
    words = {}
    for r in routes:
        site = int(r['site'], 0)
        if site not in expected or site in seen:
            raise ValueError(f'unexpected gyro site {site:#x}')
        seen.add(site)
        sym, target = expected[site]
        word = 0x94000000 | (((target - site) >> 2) & 0x03ffffff)
        if r['symbol'] != sym or int(r['before'], 0) != word or not r.get('link') or r.get('call_gate'):
            raise ValueError(f'invalid gyro route at {site:#x}')
        if original is not None and original[site - BASE:site - BASE + 4] != word.to_bytes(4, 'little'):
            raise ValueError(f'gyro preimage mismatch at {site:#x}')
        words[site] = word
    return [
        f'Z502_GYRO_IMU_SITE=UINT64_C(0x40c8b450)',
        f'Z502_GYRO_IMU_STOCK=UINT32_C({words[0x40c8b450]:#x})',
        f'Z502_GYRO_OPEN_SITE=UINT64_C(0x402e2ca8)',
        f'Z502_GYRO_OPEN_STOCK=UINT32_C({words[0x402e2ca8]:#x})',
        f'Z502_GYRO_CREAT_SITE=UINT64_C(0x402e2f58)',
        f'Z502_GYRO_CREAT_STOCK=UINT32_C({words[0x402e2f58]:#x})',
        f'Z502_GYRO_STOP_SITE=UINT64_C(0x40cf1060)',
        f'Z502_GYRO_STOP_STOCK=UINT32_C({words[0x40cf1060]:#x})',
        f'Z502_GYRO_IMU_I2C_HANDLE=UINT64_C({vals["imu_i2c_handle"]:#x})',
        f'Z502_GYRO_IMU_IS_ICM=UINT64_C({vals["imu_is_icm"]:#x})',
        f'Z502_GYRO_MOVIE_REC_STATE=UINT64_C({vals["movie_rec_state"]:#x})',
        f'Z502_GYRO_IMU_STOCK_READ=UINT64_C({vals["imu_stock_read"]:#x})',
        f'Z502_GYRO_IMU_WRITE_REG=UINT64_C({vals["imu_write_reg"]:#x})',
        f'Z502_GYRO_I2C_LOCK=UINT64_C({vals["i2c_lock"]:#x})',
        f'Z502_GYRO_I2C_XFER=UINT64_C({vals["i2c_xfer"]:#x})',
        f'Z502_GYRO_I2C_UNLOCK=UINT64_C({vals["i2c_unlock"]:#x})',
        f'Z502_GYRO_FILE_DISPATCH=UINT64_C({vals["file_dispatch"]:#x})',
        f'Z502_GYRO_CARD_OPEN=UINT64_C({vals["card_open"]:#x})',
        f'Z502_GYRO_CARD_CREAT=UINT64_C({vals["card_creat"]:#x})',
        f'Z502_GYRO_CARD_READ=UINT64_C({vals["card_read"]:#x})',
        f'Z502_GYRO_CARD_WRITE=UINT64_C({vals["card_write"]:#x})',
        f'Z502_GYRO_CARD_CLOSE=UINT64_C({vals["card_close"]:#x})',
        f'Z502_GYRO_CARD_SEEK64=UINT64_C({vals["card_seek64"]:#x})',
        f'Z502_GYRO_CARD_UNLINK=UINT64_C({vals["card_unlink"]:#x})',
        f'Z502_GYRO_TKHD_WRITER=UINT64_C({vals["tkhd_writer"]:#x})',
    ]


def _z50ii_lens_info_defines(spec, original=None):
    """Verify read-only Z50II Slot 28 focal length and focus distance addresses."""
    cfg = spec['lens_info']
    expected_keys = {
        'group_table_entry', 'focal_item_entry', 'focal_ram_addr',
        'exact_focal_ram_addr', 'mf_bar_ram_addr',
        'dist_mm_ram_addr', 'dist_mft_ram_addr', 'dist_valid_ram_addr',
        'prop_store_site', 'prop_store_sig',
        'dist_publish_site', 'dist_publish_sig',
        'live_dist_copy_site', 'live_dist_copy_sig',
        'live_focal_copy_site', 'live_focal_copy_sig',
    }
    if set(cfg) != expected_keys:
        raise ValueError('invalid lens_info profile keys')
    group_entry = int(str(cfg['group_table_entry']), 0)
    focal_entry = int(str(cfg['focal_item_entry']), 0)
    focal_ram = int(str(cfg['focal_ram_addr']), 0)
    exact_ram = int(str(cfg['exact_focal_ram_addr']), 0)
    bar_ram = int(str(cfg['mf_bar_ram_addr']), 0)
    dist_mm = int(str(cfg['dist_mm_ram_addr']), 0)
    dist_mft = int(str(cfg['dist_mft_ram_addr']), 0)
    dist_valid = int(str(cfg['dist_valid_ram_addr']), 0)
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    for name, addr, sz in (
        ('focal_ram_addr', focal_ram, 4),
        ('exact_focal_ram_addr', exact_ram, 8),
        ('mf_bar_ram_addr', bar_ram, 4),
        ('dist_mm_ram_addr', dist_mm, 4),
        ('dist_mft_ram_addr', dist_mft, 4),
        ('dist_valid_ram_addr', dist_valid, 4),
    ):
        if not (lo <= addr <= hi - sz) or (addr % 4) != 0:
            raise ValueError(f'invalid lens_info RAM address {name}={addr:#x}')
    if dist_mft != dist_mm + 4 or dist_valid != dist_mm + 8:
        raise ValueError('invalid lens_info distance RAM adjacency')
    sigs = (
        ('prop_store', int(str(cfg['prop_store_site']), 0), bytes.fromhex(str(cfg['prop_store_sig']))),
        ('dist_publish', int(str(cfg['dist_publish_site']), 0), bytes.fromhex(str(cfg['dist_publish_sig']))),
        ('live_dist_copy', int(str(cfg['live_dist_copy_site']), 0), bytes.fromhex(str(cfg['live_dist_copy_sig']))),
        ('live_focal_copy', int(str(cfg['live_focal_copy_site']), 0), bytes.fromhex(str(cfg['live_focal_copy_sig']))),
    )
    for label, _, sig in sigs:
        if len(sig) != 16:
            raise ValueError(f'invalid lens_info {label} signature length')
    if original is not None:
        g_off = group_entry - BASE
        valid = int.from_bytes(original[g_off:g_off + 4], 'little')
        base_idx, count = struct.unpack_from('<HH', original, g_off + 0x18)
        if valid != 0x394 or base_idx != 2857 or count != 232:
            raise ValueError(f'lens_info DataService group 0x24 mismatch at {group_entry:#x}')
        typ, size, ram = struct.unpack_from('<IIQ', original, focal_entry - BASE)
        if typ != 3 or size != 4 or ram != focal_ram:
            raise ValueError(
                f'lens_info focal item mismatch at {focal_entry:#x}: '
                f'type={typ}, size={size}, ram={ram:#x} (want 3, 4, {focal_ram:#x})'
            )
        for label, site, want in sigs:
            got = original[site - BASE:site - BASE + len(want)]
            if got != want:
                raise ValueError(f'lens_info {label} preimage mismatch at {site:#x}')
    return [
        f'Z502_LENS_FOCAL_ADDR=UINT64_C({focal_ram:#x})',
        f'Z502_LENS_EXACT_FOCAL_ADDR=UINT64_C({exact_ram:#x})',
        f'Z502_LENS_MF_BAR_ADDR=UINT64_C({bar_ram:#x})',
        f'Z502_LENS_DIST_MM_ADDR=UINT64_C({dist_mm:#x})',
        f'Z502_LENS_DIST_MFT_ADDR=UINT64_C({dist_mft:#x})',
        f'Z502_LENS_DIST_VALID_ADDR=UINT64_C({dist_valid:#x})',
    ]


def _z50ii_shutter_count_defines(spec, original=None):
    """Verify read-only DataService group 0x49 shutter counters (0x4904 mech, 0x4905 total)."""
    cfg = spec['shutter_count']
    expected_keys = {
        'group_table_entry', 'mech_item_entry', 'total_item_entry',
        'mech_ram_addr', 'total_ram_addr',
        'get_info_site', 'get_info_sig', 'capture_inc_site', 'capture_inc_sig',
    }
    if set(cfg) != expected_keys:
        raise ValueError('invalid shutter_count profile keys')
    group_entry = int(str(cfg['group_table_entry']), 0)
    mech_entry = int(str(cfg['mech_item_entry']), 0)
    total_entry = int(str(cfg['total_item_entry']), 0)
    mech_ram = int(str(cfg['mech_ram_addr']), 0)
    total_ram = int(str(cfg['total_ram_addr']), 0)
    get_site = int(str(cfg['get_info_site']), 0)
    inc_site = int(str(cfg['capture_inc_site']), 0)
    get_sig = bytes.fromhex(str(cfg['get_info_sig']))
    inc_sig = bytes.fromhex(str(cfg['capture_inc_sig']))
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    if not (lo <= mech_ram <= hi - 8) or total_ram != mech_ram + 4 or (mech_ram % 4) != 0:
        raise ValueError(f'invalid shutter_count RAM addresses: mech={mech_ram:#x}, total={total_ram:#x}')
    if total_entry != mech_entry + 0x18 or len(get_sig) != 16 or len(inc_sig) != 32:
        raise ValueError('invalid shutter_count table/signature specification')
    if original is not None:
        g_off = group_entry - BASE
        valid = int.from_bytes(original[g_off:g_off + 4], 'little')
        base_idx, count = struct.unpack_from('<HH', original, g_off + 0x18)
        if valid != 52 or base_idx != 3968 or count != 16:
            raise ValueError(f'shutter_count DataService group 0x49 mismatch at {group_entry:#x}')
        for label, entry_va, want_ram in (('mech', mech_entry, mech_ram), ('total', total_entry, total_ram)):
            typ, size, ram = struct.unpack_from('<IIQ', original, entry_va - BASE)
            if typ != 3 or size != 4 or ram != want_ram:
                raise ValueError(
                    f'shutter_count {label} item mismatch at {entry_va:#x}: '
                    f'type={typ}, size={size}, ram={ram:#x} (want 3, 4, {want_ram:#x})'
                )
        for label, site, want in (('get_info', get_site, get_sig), ('capture_inc', inc_site, inc_sig)):
            got = original[site - BASE:site - BASE + len(want)]
            if got != want:
                raise ValueError(f'shutter_count {label} preimage mismatch at {site:#x}')
    return [
        f'Z502_SHUTTER_MECH_ADDR=UINT64_C({mech_ram:#x})',
        f'Z502_SHUTTER_TOTAL_ADDR=UINT64_C({total_ram:#x})',
    ]


def _z50ii_iso_double_defines(spec, original=None):
    """Verify Z50II Slot 25 ISO double-press Auto ISO hook and stock symbols."""
    cfg = spec['iso_double']
    expected_keys = {
        'dequeue_site', 'dequeue_before', 'dequeue_sig',
        'stock_dequeue', 'stock_dequeue_sig',
        'stock_get', 'stock_get_sig',
        'stock_write', 'stock_write_sig',
        'stock_iso_allowed', 'stock_iso_allowed_sig',
        'options_fn', 'options_fn_sig',
        'options_table', 'shooting_screen',
    }
    if set(cfg) != expected_keys:
        raise ValueError('invalid iso_double profile keys')
    site = int(str(cfg['dequeue_site']), 0)
    before = int(str(cfg['dequeue_before']), 0)
    stock_deq = int(str(cfg['stock_dequeue']), 0)
    stock_get = int(str(cfg['stock_get']), 0)
    stock_write = int(str(cfg['stock_write']), 0)
    stock_allow = int(str(cfg['stock_iso_allowed']), 0)
    options_fn = int(str(cfg['options_fn']), 0)
    options_tbl = int(str(cfg['options_table']), 0)
    screen_addr = int(str(cfg['shooting_screen']), 0)
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    if not (lo <= options_tbl <= hi - 32) or (options_tbl % 4) != 0:
        raise ValueError(f'invalid iso_double options_table {options_tbl:#x}')
    if not (lo <= screen_addr < hi):
        raise ValueError(f'invalid iso_double shooting_screen {screen_addr:#x}')
    sigs = (
        ('dequeue_site', site, bytes.fromhex(str(cfg['dequeue_sig']))),
        ('stock_dequeue', stock_deq, bytes.fromhex(str(cfg['stock_dequeue_sig']))),
        ('stock_get', stock_get, bytes.fromhex(str(cfg['stock_get_sig']))),
        ('stock_write', stock_write, bytes.fromhex(str(cfg['stock_write_sig']))),
        ('stock_iso_allowed', stock_allow, bytes.fromhex(str(cfg['stock_iso_allowed_sig']))),
        ('options_fn', options_fn, bytes.fromhex(str(cfg['options_fn_sig']))),
    )
    for label, addr, sig in sigs:
        if (addr % 4) != 0 or len(sig) < 8 or (len(sig) % 4) != 0:
            raise ValueError(f'invalid iso_double signature spec for {label}')
    if int.from_bytes(sigs[0][2][:4], 'little') != before:
        raise ValueError('iso_double dequeue_before mismatch with dequeue_sig')
    if original is not None:
        for label, addr, want in sigs:
            got = original[addr - BASE:addr - BASE + len(want)]
            if got != want:
                raise ValueError(f'iso_double {label} preimage mismatch at {addr:#x}')
    return [
        f'Z502_ISO_DBL_SITE=UINT64_C({site:#x})',
        f'Z502_ISO_DBL_BEFORE=UINT32_C({before:#x})',
        f'Z502_ISO_DBL_STOCK_DEQ=UINT64_C({stock_deq:#x})',
        f'Z502_ISO_DBL_STOCK_GET=UINT64_C({stock_get:#x})',
        f'Z502_ISO_DBL_STOCK_WRITE=UINT64_C({stock_write:#x})',
        f'Z502_ISO_DBL_STOCK_ALLOW=UINT64_C({stock_allow:#x})',
        f'Z502_ISO_DBL_OPTIONS_TBL=UINT64_C({options_tbl:#x})',
        f'Z502_ISO_DBL_SCREEN=UINT64_C({screen_addr:#x})',
    ]


def _z50ii_face_dpad_defines(spec, original=None):
    """Verify Z50II Slot 26 Auto-area AF 4-way D-pad subject selection anchors."""
    cfg = spec['face_dpad']
    expected_keys = {
        'site', 'before', 'stock_take', 'stock_take_sig',
        'stock_take_body', 'stock_take_body_sig',
        'check_site', 'check_sig',
        'tables_load_site', 'tables_load_sig',
        'table_addr', 'parts_addr', 'detection_addr',
        'current_addr', 'current_id_addr',
    }
    if set(cfg) != expected_keys:
        raise ValueError('invalid face_dpad profile keys')
    site = int(str(cfg['site']), 0)
    before = int(str(cfg['before']), 0)
    stock_take = int(str(cfg['stock_take']), 0)
    stock_take_body = int(str(cfg['stock_take_body']), 0)
    check_site = int(str(cfg['check_site']), 0)
    tables_load_site = int(str(cfg['tables_load_site']), 0)
    table_addr = int(str(cfg['table_addr']), 0)
    parts_addr = int(str(cfg['parts_addr']), 0)
    detection_addr = int(str(cfg['detection_addr']), 0)
    current_addr = int(str(cfg['current_addr']), 0)
    current_id_addr = int(str(cfg['current_id_addr']), 0)
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    for name, addr in (
        ('table_addr', table_addr), ('parts_addr', parts_addr),
        ('detection_addr', detection_addr), ('current_addr', current_addr),
        ('current_id_addr', current_id_addr),
    ):
        if not (lo <= addr <= hi - 8) or (addr % 4) != 0:
            raise ValueError(f'invalid face_dpad {name} {addr:#x}')
    if parts_addr != table_addr + 8:
        raise ValueError(f'invalid face_dpad parts_addr {parts_addr:#x} != {table_addr + 8:#x}')
    sigs = (
        ('site', site, before.to_bytes(4, 'little')),
        ('stock_take', stock_take, bytes.fromhex(str(cfg['stock_take_sig']))),
        ('stock_take_body', stock_take_body, bytes.fromhex(str(cfg['stock_take_body_sig']))),
        ('check_site', check_site, bytes.fromhex(str(cfg['check_sig']))),
        ('tables_load_site', tables_load_site, bytes.fromhex(str(cfg['tables_load_sig']))),
    )
    for label, addr, sig in sigs:
        if (addr % 4) != 0 or len(sig) < 4 or (len(sig) % 4) != 0:
            raise ValueError(f'invalid face_dpad signature spec for {label}')
    if original is not None:
        for label, addr, want in sigs:
            got = original[addr - BASE:addr - BASE + len(want)]
            if got != want:
                raise ValueError(f'face_dpad {label} preimage mismatch at {addr:#x}')
    return [
        f'Z502_FACE_DPAD_SITE=UINT64_C({site:#x})',
        f'Z502_FACE_DPAD_BEFORE=UINT32_C({before:#x})',
        f'Z502_FACE_DPAD_STOCK_TAKE=UINT64_C({stock_take:#x})',
        f'Z502_FACE_DPAD_TABLE_ADDR=UINT64_C({table_addr:#x})',
        f'Z502_FACE_DPAD_PARTS_ADDR=UINT64_C({parts_addr:#x})',
        f'Z502_FACE_DPAD_DETECTION_ADDR=UINT64_C({detection_addr:#x})',
        f'Z502_FACE_DPAD_CURRENT_ADDR=UINT64_C({current_addr:#x})',
        f'Z502_FACE_DPAD_CURRENT_ID_ADDR=UINT64_C({current_id_addr:#x})',
    ]


def _z50ii_spaf_defines(spec, original=None):
    """Verify Z50II Slot 27 Single-point AF subject detection anchors."""
    cfg = spec['spaf']
    expected_keys = {
        's1_site', 's1_before',
        'stock_s1', 'stock_s1_sig',
        'grid_to_px', 'grid_to_px_sig',
        'subject_filter', 'subject_filter_sig',
        'subject_mode_check', 'subject_mode_check_sig',
        'target_commit', 'target_commit_sig',
        's1_state_addr',
        'arb_eval', 'arb_eval_sig',
        'arb_notify', 'arb_notify_sig',
        'arb_commit', 'arb_commit_sig',
        'flags_merge_site', 'flags_merge_before',
        'flags_merge_taken', 'flags_merge_taken_sig',
        's2_site', 's2_before',
        's2_resume', 's2_resume_sig',
        'naturalize_site', 'naturalize_before',
        'naturalize_taken', 'naturalize_taken_sig',
        'naturalize_resume', 'naturalize_resume_sig',
    }
    if set(cfg) != expected_keys:
        raise ValueError('invalid spaf profile keys')
    s1_site = int(str(cfg['s1_site']), 0)
    s1_before = int(str(cfg['s1_before']), 0)
    stock_s1 = int(str(cfg['stock_s1']), 0)
    grid_to_px = int(str(cfg['grid_to_px']), 0)
    subject_filter = int(str(cfg['subject_filter']), 0)
    subject_mode_check = int(str(cfg['subject_mode_check']), 0)
    target_commit = int(str(cfg['target_commit']), 0)
    s1_state_addr = int(str(cfg['s1_state_addr']), 0)
    arb_eval = int(str(cfg['arb_eval']), 0)
    arb_notify = int(str(cfg['arb_notify']), 0)
    arb_commit = int(str(cfg['arb_commit']), 0)
    flags_merge_site = int(str(cfg['flags_merge_site']), 0)
    flags_merge_before = int(str(cfg['flags_merge_before']), 0)
    flags_merge_taken = int(str(cfg['flags_merge_taken']), 0)
    s2_site = int(str(cfg['s2_site']), 0)
    s2_before = int(str(cfg['s2_before']), 0)
    s2_resume = int(str(cfg['s2_resume']), 0)
    naturalize_site = int(str(cfg['naturalize_site']), 0)
    naturalize_before = int(str(cfg['naturalize_before']), 0)
    naturalize_taken = int(str(cfg['naturalize_taken']), 0)
    naturalize_resume = int(str(cfg['naturalize_resume']), 0)
    lo, hi = TARGETS['z50ii-c103']['ddr_range']
    if not (lo <= s1_state_addr <= hi - 0x40) or (s1_state_addr % 4) != 0:
        raise ValueError(f'invalid spaf s1_state_addr {s1_state_addr:#x}')
    if (flags_merge_taken <= flags_merge_site or s2_resume != s2_site + 4 or
            naturalize_resume != naturalize_site + 4 or naturalize_taken >= naturalize_site):
        raise ValueError('invalid spaf resume/taken address relationship')
    sigs = (
        ('s1_site', s1_site, s1_before.to_bytes(4, 'little')),
        ('stock_s1', stock_s1, bytes.fromhex(str(cfg['stock_s1_sig']))),
        ('grid_to_px', grid_to_px, bytes.fromhex(str(cfg['grid_to_px_sig']))),
        ('subject_filter', subject_filter, bytes.fromhex(str(cfg['subject_filter_sig']))),
        ('subject_mode_check', subject_mode_check, bytes.fromhex(str(cfg['subject_mode_check_sig']))),
        ('target_commit', target_commit, bytes.fromhex(str(cfg['target_commit_sig']))),
        ('arb_eval', arb_eval, bytes.fromhex(str(cfg['arb_eval_sig']))),
        ('arb_notify', arb_notify, bytes.fromhex(str(cfg['arb_notify_sig']))),
        ('arb_commit', arb_commit, bytes.fromhex(str(cfg['arb_commit_sig']))),
        ('flags_merge_site', flags_merge_site, flags_merge_before.to_bytes(4, 'little')),
        ('flags_merge_taken', flags_merge_taken, bytes.fromhex(str(cfg['flags_merge_taken_sig']))),
        ('s2_site', s2_site, s2_before.to_bytes(4, 'little')),
        ('s2_resume', s2_resume, bytes.fromhex(str(cfg['s2_resume_sig']))),
        ('naturalize_site', naturalize_site, naturalize_before.to_bytes(4, 'little')),
        ('naturalize_taken', naturalize_taken, bytes.fromhex(str(cfg['naturalize_taken_sig']))),
        ('naturalize_resume', naturalize_resume, bytes.fromhex(str(cfg['naturalize_resume_sig']))),
    )
    for label, addr, sig in sigs:
        if (addr % 4) != 0 or len(sig) < 4 or (len(sig) % 4) != 0:
            raise ValueError(f'invalid spaf signature spec for {label}')
    if original is not None:
        for label, addr, want in sigs:
            got = original[addr - BASE:addr - BASE + len(want)]
            if got != want:
                raise ValueError(f'spaf {label} preimage mismatch at {addr:#x}')
    return [
        f'Z502_SPAF_STOCK_S1=UINT64_C({stock_s1:#x})',
        f'Z502_SPAF_GRID_TO_PX=UINT64_C({grid_to_px:#x})',
        f'Z502_SPAF_SUBJECT_FILTER=UINT64_C({subject_filter:#x})',
        f'Z502_SPAF_SUBJECT_MODE_CHECK=UINT64_C({subject_mode_check:#x})',
        f'Z502_SPAF_TARGET_COMMIT=UINT64_C({target_commit:#x})',
        f'Z502_SPAF_S1_STATE_ADDR=UINT64_C({s1_state_addr:#x})',
        f'Z502_SPAF_ARB_EVAL=UINT64_C({arb_eval:#x})',
        f'Z502_SPAF_ARB_NOTIFY=UINT64_C({arb_notify:#x})',
        f'Z502_SPAF_ARB_COMMIT=UINT64_C({arb_commit:#x})',
        f'Z502_SPAF_FLAGS_MERGE_TAKEN={flags_merge_taken:#x}',
        f'Z502_SPAF_FLAGS_MERGE_RESUME={flags_merge_site + 4:#x}',
        f'Z502_SPAF_S2_RESUME={s2_resume:#x}',
        f'Z502_SPAF_NATURALIZE_TAKEN={naturalize_taken:#x}',
        f'Z502_SPAF_NATURALIZE_RESUME={naturalize_resume:#x}',
    ]


def _load_module_service_routes(target, original):
    if target == 'z50ii-c103':
        spec = load_z50ii_module_services_spec(ROOT)
    else:
        spec_path = ROOT / f'targets/{target}-module-services.json'
        spec = json.loads(spec_path.read_text(encoding='utf-8'))
    if spec['target'] != target or not spec['routes']:
        raise ValueError(f'{target} module_service target mismatch or empty routes')
    out = []
    for row in spec['routes']:
        site = int(row['site'], 0)
        expect = int(row['before'], 0).to_bytes(4, 'little')
        actual = original[site - BASE:site - BASE + 4]
        if actual != expect:
            raise ValueError(f'{target} module_service preimage mismatch at {site:#x}: {actual.hex()} != {expect.hex()}')
        out.append(dict(site=site, symbol=row['symbol'], link=bool(row['link']), before=expect.hex(), call_gate=bool(row.get('call_gate', False))))
    if target == 'z50ii-c103':
        _z50ii_orientation_defines(spec, original)
        _z50ii_highlight_defines(spec, original)
        _z50ii_color_lut_defines(spec, original)
        _z50ii_wav_shutter_defines(spec, original)
        _z50ii_rec_beep_defines(spec, original)
        _z50ii_ui_theme_defines(spec, original)
        _z50ii_photo_finish_defines(spec, original)
        _z50ii_h265_quality_defines(spec, original)
        _z50ii_raw_precapture_defines(spec, original)
        _z50ii_af_models_defines(spec, original)
        _z50ii_display_scene_defines(spec, original)
        _z50ii_imenu_row_defines(spec, original)
        _z50ii_battery_hud_defines(spec, original)
        _z50ii_gyro_defines(spec, original)
        _z50ii_shutter_count_defines(spec, original)
        _z50ii_iso_double_defines(spec, original)
        _z50ii_face_dpad_defines(spec, original)
        _z50ii_spaf_defines(spec, original)
        _z50ii_lens_info_defines(spec, original)
    return out


def _inspect_port_tables(plan, original):
    from inspect_nor_resource import verify_nor_resource
    from inspect_nor_cpu import merge_byte_ranges, verify_nor_cpu
    from inspect_nor_layout import decode_layout
    from inspect_card_format import inspect_card_format
    from inspect_nvm_guard import inspect_nvm_guard
    from displaced import SITES as DISPLACED_SITES
    target = plan['target']
    resource = verify_nor_resource(target, original)
    nor_cpu = verify_nor_cpu(target, original)
    card_fmt = inspect_card_format(target, original)
    nvm_guard = inspect_nvm_guard(target, original)
    nor_layout = decode_layout(original, TARGETS[target]['nor_layout_offset'], BASE)
    [code_end] = [row['mapped_end'] for row in nor_layout if row['name'] == 'SOLID']
    nor_end = nor_layout[-1]['mapped_end']
    desc = target_build_descriptor(target)
    displaced_16 = set(DISPLACED_SITES[target].values())
    if desc['capture_trampolines_module']:
        import importlib
        cap_mod = importlib.import_module(desc['capture_trampolines_module'])
        displaced_16.update(addr for addr, _ in (*cap_mod.HOOKS.values(), *cap_mod.RUNTIME_HOOKS.values()))
    extra_routes = [
        dict(site=resource['site'], symbol='fx_card_nor_pointer_gate', link=False, before=resource['before']),
        dict(site=resource['site2'], symbol='fx_card_nor_pointer_gate', link=False, before=resource['before2']),
        dict(site=resource['site3'], symbol='fx_card_nor_rom_pointer_gate', link=False, before=resource['before3']),
        dict(site=resource['copy_submit'], symbol='fx_card_nor_copy_submit_gate', link=False, before=resource['copy_submit_before']),
        dict(site=nor_cpu['callback_wrapper'], symbol='fx_card_nor_callback_gate', link=False, before=nor_cpu['callback_wrapper_before']),
        dict(site=nor_cpu['mmu_unmap'], symbol='fx_card_nor_mmu_unmap_gate', link=False, before=nor_cpu['mmu_unmap_before']),
        dict(site=nor_cpu['mmu_map'], symbol='fx_card_nor_mmu_map_gate', link=False, before=nor_cpu['mmu_map_before']),
        dict(site=nor_cpu['mmu_protect'], symbol='fx_card_nor_mmu_protect_gate', link=False, before=nor_cpu['mmu_protect_before']),
        dict(site=card_fmt['format_site'], symbol='fx_card_safe_format_gate', link=False, before=card_fmt['format_before']),
        dict(site=card_fmt['format_mbr_site'], symbol='fx_card_safe_format_mbr_gate', link=False, before=card_fmt['format_mbr_before']),
        dict(site=nvm_guard['write_schema_site'], symbol='fx_card_nvm_write_schema_gate', link=False, before=nvm_guard['write_schema_before']),
        dict(site=nvm_guard['read_schema_site'], symbol='fx_card_nvm_read_schema_gate', link=False, before=nvm_guard['read_schema_before']),
        dict(site=nvm_guard['write_block_site'], symbol='fx_card_nvm_write_block_gate', link=False, before=nvm_guard['write_block_before']),
        dict(site=nvm_guard['read_block_site'], symbol='fx_card_nvm_read_block_gate', link=False, before=nvm_guard['read_block_before']),
        dict(site=nvm_guard['erase_block_site'], symbol='fx_card_nvm_erase_block_gate', link=False, before=nvm_guard['erase_block_before']),
    ]
    if target in ('z63-c201', 'z50ii-c103'):
        extra_routes.extend(_load_module_service_routes(target, original))
    routes = sorted([*plan['routes'], *extra_routes], key=lambda row: row['site'])
    route_ranges = [(row['site'], row['site'] + (16 if row['site'] in displaced_16 else 4)) for row in routes]
    resource_ranges = [
        (resource['getter'], resource['getter'] + 20), (resource['getter2'], resource['getter2'] + 0x44),
        (resource['inner'], resource['inner'] + 40), (resource['describe'], resource['describe'] + 128),
        (resource['describe_inner'], resource['describe_inner'] + 236), (resource['descriptor'], resource['descriptor'] + 56),
        (resource['group'], resource['group'] + 64), (resource['bank_select'], resource['bank_select'] + 128),
        (resource['copy_submit'], resource['copy_submit'] + 0x108), (resource['copy_xlate'], resource['copy_xlate'] + 0x80),
        (resource['copy_wait'], resource['copy_wait'] + 0x80), (resource['copy_event_wait'], resource['copy_event_wait'] + 0x40),
    ]
    protected = merge_byte_ranges([*nor_cpu['protected_ranges'], *resource_ranges, *route_ranges])
    return dict(
        target=target, resource=resource, nor_cpu=nor_cpu, card_fmt=card_fmt,
        nvm_guard=nvm_guard, code_end=code_end, nor_end=nor_end, routes=routes, protected=protected,
    )


def _write_card_port_data_header(out, plan, info, *, application_identity=None):
    target, card_fmt, nvm_guard, nor_cpu = info['target'], info['card_fmt'], info['nvm_guard'], info['nor_cpu']
    port_cfg = TARGETS[target]['port']
    boot_drive = TARGETS[target].get('boot_drive', 'A')
    media_dirs = [
        (boot_drive + d[1:]) if (len(d) >= 2 and d[1] == ':') else f'{boot_drive}:\\{d.lstrip(chr(92) + "/")}'
        for d in card_fmt['media_dirs']
    ]
    media_literals = ', '.join(json.dumps(d) for d in media_dirs)
    nvm_masks = ', '.join(f'UINT64_C({w:#018x})' for w in nvm_guard['masks'])
    replay_rows = ', '.join(f'{{{bid:#x}u, {sz:#x}u, (uintptr_t)UINT64_C({ram:#x})}}' for bid, ram, sz in nvm_guard['replay_blocks'])
    app_id = application_identity or plan['application_sha256']
    app_sha = ', '.join(str(b) for b in bytes.fromhex(app_id))
    ram_lo, ram_hi = nor_cpu['ram_range']
    defs = [
        f'#define FX_PORT_SF_ALLOC UINT64_C({port_cfg["HEAP_ALLOCATE"]:#x})',
        f'#define FX_PORT_SF_RELEASE UINT64_C({port_cfg["HEAP_RELEASE"]:#x})',
        f'#define FX_PORT_SF_DIR_OPEN UINT64_C({port_cfg["CARD_DIR_OPEN"]:#x})',
        f'#define FX_PORT_SF_DIR_NEXT UINT64_C({port_cfg["CARD_DIR_NEXT"]:#x})',
        f'#define FX_PORT_SF_DIR_CLOSE UINT64_C({port_cfg["CARD_DIR_CLOSE"]:#x})',
        f'#define FX_PORT_SF_UNLINK UINT64_C({card_fmt.get("unlink", port_cfg["CARD_UNLINK"]):#x})',
        f'#define FX_PORT_SF_RMDIR UINT64_C({card_fmt["rmdir"]:#x})',
        f'#define FX_PORT_SF_MKDIR UINT64_C({card_fmt["mkdir"]:#x})',
        f'#define FX_PORT_SF_SETATTR UINT64_C({card_fmt["setattr"]:#x})',
        f'#define FX_PORT_SF_SYNC UINT64_C({card_fmt.get("sync", 0):#x})',
        f'#define FX_PORT_SF_UNMOUNT UINT64_C({card_fmt.get("unmount", 0):#x})',
        f'#define FX_PORT_SF_MEDIA_DIRS {{{media_literals}}}',
        f"#define FX_PORT_SF_BOOT_DRIVE '{boot_drive}'",
        f'#define FX_PORT_NVM_MASKS {{{nvm_masks}}}',
        f'#define FX_PORT_NVM_REPLAY_SPECS {{{replay_rows}}}',
        f'#define FX_PORT_NVM_RAM_LO UINT64_C({ram_lo:#x})',
        f'#define FX_PORT_NVM_RAM_HI UINT64_C({ram_hi:#x})',
        f'#define FX_PORT_NVM_ALLOC UINT64_C({port_cfg["HEAP_ALLOCATE"]:#x})',
        f'#define FX_PORT_NVM_RELEASE UINT64_C({port_cfg["HEAP_RELEASE"]:#x})',
        f'#define FX_PORT_NVM_OPEN UINT64_C({port_cfg["CARD_OPEN"]:#x})',
        f'#define FX_PORT_NVM_READ UINT64_C({port_cfg["CARD_READ"]:#x})',
        f'#define FX_PORT_NVM_WRITE UINT64_C({port_cfg["CARD_WRITE"]:#x})',
        f'#define FX_PORT_NVM_CLOSE UINT64_C({port_cfg["CARD_CLOSE"]:#x})',
        f'#define FX_PORT_NVM_UNLINK UINT64_C({port_cfg["CARD_UNLINK"]:#x})',
        f'#define FX_PORT_NVM_MKDIR UINT64_C({card_fmt["mkdir"]:#x})',
        f'#define FX_PORT_NVM_TASK_DELAY UINT64_C({port_cfg["TASK_DELAY"]:#x})',
        f"#define FX_PORT_NVM_BOOT_DRIVE '{boot_drive}'",
        f'#define FX_PORT_NVM_TAG6 "{firmware_tag(app_id)}"',
        f'#define FX_PORT_NVM_TARGET_SHA {{{app_sha}}}',
    ]
    (out / 'card_port_generated_data.h').write_text('\n'.join(defs) + '\n', encoding='ascii')


def make_port_source(out, plan, core, original, boot_site, *, application_identity=None):
    from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
    decode, info = Cs(CS_ARCH_ARM64, CS_MODE_ARM), _inspect_port_tables(plan, original)
    _write_card_port_data_header(out, plan, info, application_identity=application_identity)
    app_id = application_identity or plan['application_sha256']
    target, routes = info['target'], info['routes']
    res, ncpu, fmt, nvm = info['resource'], info['nor_cpu'], info['card_fmt'], info['nvm_guard']
    fns, tbls = TARGETS[target]['functions'], TARGETS[target]['tables']
    [dispatch] = [row['symbol'] for row in routes if row['site'] == boot_site]
    ram_args = ','.join(hex(x) for x in (*res['copy_ram'], *res['copy_alt_ram']))
    cpu_ptrs = (
        f'{tbls["rtos.mmu.context"][0]:#x}', f'{ncpu["mmu_translate"]:#x}', f'{ncpu["mmu_attributes"]:#x}',
        'fx_card_nor_mmu_map_original', 'fx_card_nor_mmu_unmap_original', f'{ncpu["mmu_invalidate"]:#x}',
        f'{ncpu["spin_init"]:#x}', f'{ncpu["spin_try"]:#x}', f'{ncpu["spin_unlock"]:#x}',
        f'{ncpu["mutex"]:#x}', f'{ncpu["event"]:#x}', f'{ncpu["callback"]:#x}',
        f'{ncpu["mutex_lock"]:#x}', f'{ncpu["mutex_try_lock"]:#x}', f'{ncpu["mutex_unlock"]:#x}',
        f'{ncpu["post"]:#x}', f'{ncpu["clear"]:#x}', f'{ncpu["event_wait"]:#x}',
    )
    asm = [
        '#include "port_card_gates.inc"',
        f'FX_CARD_PORT_HEADER_BEGIN {PORT_MAGIC:#x},{PORT_ABI},{HEADER.size}',
        '.byte ' + ','.join(str(v) for v in bytes.fromhex(app_id + core['core_abi_sha256'])),
        f'FX_CARD_PORT_HEADER_TAIL {dispatch}',
        'FX_CARD_PORT_U64_ITEM fx_port_services',
        'FX_CARD_PORT_PHASE_AND_TEXT',
        f'FX_CARD_NOR_POINTER_GATE fx_card_nor_pointer_gate,{res["inner"]:#x}',
        f'FX_CARD_NOR_POINTER_GATE fx_card_nor_rom_pointer_gate,{res["getter2_rom"]:#x}',
        f'FX_CARD_NOR_COPY_SUBMIT_GATE {_u32_le(res["copy_submit_before"])},{res["copy_submit"] + 4:#x},'
        f'{fns["rtos.memory.allocate"]:#x},{fns["rtos.memory.release"]:#x},{ram_args},'
        f'{ncpu["code_begin"]:#x},{info["nor_end"]:#x},{res["copy_xlate"]:#x}',
        'FX_CARD_NOR_CALLBACK_GATE',
        *(f'FX_CARD_NOR_MMU_GATE {k},{_u32_le(ncpu[f"mmu_{k}_before"])},{ncpu[f"mmu_{k}"] + 4:#x}' for k in ('unmap', 'map', 'protect')),
        f'FX_CARD_SAFE_FORMAT_GATE fx_card_safe_format_gate,{_u32_le(fmt["format_before"])},{fmt["format_site"] + 4:#x}',
        f'FX_CARD_SAFE_FORMAT_GATE fx_card_safe_format_mbr_gate,{_u32_le(fmt["format_mbr_before"])},{fmt["format_mbr_site"] + 4:#x}',
        *(f'FX_CARD_NVM_WRITE_GATE fx_card_nvm_{k}_gate,fx_card_port_nvm_{k},{_u32_le(nvm[f"{k}_before"])},{nvm[f"{k}_site"] + 4:#x}'
          for k in ('write_schema', 'write_block', 'erase_block')),
        f'FX_CARD_NVM_READ_SCHEMA_GATE {_u32_le(nvm["read_schema_before"])},{nvm["read_schema_site"] + 4:#x}',
        f'FX_CARD_NVM_READ_BLOCK_GATE {_u32_le(nvm["read_block_before"])},{nvm["read_block_site"] + 4:#x}',
        'FX_CARD_NOR_CPU_PROTECTED_BEGIN',
        *(f'FX_CARD_NOR_CPU_PROTECTED_PAIR {a:#x},{b:#x}' for a, b in info['protected']),
        'FX_CARD_NOR_CPU_PROFILE_BEGIN',
        *(f'FX_CARD_PORT_U64_ITEM {p}' for p in cpu_ptrs),
        f'FX_CARD_NOR_CPU_PROFILE_END {ncpu["ram_range"][0]:#x},{ncpu["ram_range"][1]:#x},'
        f'{ncpu["code_begin"]:#x},{info["code_end"]:#x},{len(info["protected"])}',
    ]
    rows, observed = [], set()
    for index, row in enumerate(routes):
        site, extension, link, before = row['site'], row['symbol'], row['link'], bytes.fromhex(row['before'])
        if (not SAFE_SYMBOL.fullmatch(extension) or type(link) is not bool or site % 4 or site in observed or
            not BASE <= site <= BASE + len(original) - 4 or (ADDRESS <= site < RESERVATION_END) or
            before != original[site - BASE:site - BASE + 4]):
            raise ValueError('native route differs from the pinned application')
        observed.add(site)
        label = f'fx_card_port_gate_{index}'
        [instruction] = decode.disasm(before, site)
        if link and instruction.mnemonic not in ('bl', 'blr') and not row.get('call_gate'):
            raise ValueError(f'original native call differs at {site:#x}')
        asm.append(f'FX_CARD_ROUTE_GATE_PREFIX {label},{extension}')
        if site == boot_site:
            if link:
                raise ValueError('boot dispatch must be a tail branch')
            before = branch(site, LOADER)
            asm.append(f'FX_CARD_ROUTE_BOOT_FALLBACK {label},{LOADER:#x}')
        else:
            asm.extend(original_flow_pie(instruction, label))
        rows.append(f'FX_CARD_ROUTE_ROW {label},{site:#x},{int.from_bytes(before, "little"):#x},{int(link)}')
    asm.extend(('FX_CARD_ROUTE_TABLE_BEGIN', *rows))
    source = out / 'card_port.S'
    source.write_text('\n'.join(asm) + '\n', encoding='ascii')
    (out / 'card_port_routes.h').write_text(f'extern const FxPortRoute fx_card_port_routes[{len(rows)}];\n', encoding='ascii')
    return source, dispatch, len(rows)


def build_port_iat_source(out, core_exports: dict, port_objects):
    """Build dynamic IAT + 12-byte call stubs for every Core function imported by this Port (SL-33)."""
    defined_in_port = set()
    for obj in port_objects:
        for line in run('llvm-nm', '--defined-only', obj).splitlines():
            parts = line.split()
            if len(parts) >= 3:
                defined_in_port.add(parts[-1])
    undef = undefined_symbols(port_objects) - defined_in_port
    # Symbols provided via linker --defsym or linker script stay excluded.
    needed = sorted(sym for sym in undef if sym in core_exports)
    lines = [
        '.section .rodata.fx_core_import_hashes,"a",%progbits', '.p2align 3',
        '.global fx_core_import_hashes', 'fx_core_import_hashes:',
    ]
    for sym in needed:
        lines.append(f'.quad 0x{core_exports[sym]}')
    lines.extend((
        '.section .bss.fx_core_iat,"aw",%nobits', '.p2align 3',
        '.global fx_core_iat', 'fx_core_iat:',
        f'.space {len(needed) * 8}',
        '.section .text.fx_core_iat_stubs,"ax",%progbits',
    ))
    for i, sym in enumerate(needed):
        off = i * 8
        lines.extend((
            '.p2align 2', f'.global {sym}', f'.type {sym},%function', f'{sym}:',
            f'adrp x16,fx_core_iat+{off}',
            f'ldr  x16,[x16,:lo12:(fx_core_iat+{off})]',
            'br   x16',
            f'.size {sym},.-{sym}',
        ))
    iat_src = out / 'port_core_iat.S'
    iat_src.write_text('\n'.join(lines) + '\n', encoding='ascii')
    return iat_src, needed


def _m6ga_body_sha256(original: bytes) -> str:
    from binascii import crc_hqx
    if len(original) <= 2 or crc_hqx(original, 0) != 0:
        raise ValueError('--m6ga-body-identity requires a CRC-16-suffixed EG member')
    return hashlib.sha256(original[:-2]).hexdigest()


def build_port(target, firmware, core_dir, destination, *, native_capture=True, sensor_trace=False, event_trace=False,
               overwrite=False, timeout=180, m6ga_body_identity=False, port_version=None, boot_report=False):
    firmware = firmware.resolve(strict=True)
    profile, original = load(target, firmware)
    app_id = _m6ga_body_sha256(original) if m6ga_body_identity else profile['sha256']
    port_defines = ['FX_CORE_PORT_DYNAMIC_DRIVE=1']
    if target in ('z63-c201', 'z50ii-c103'):
        port_defines.append('FX_Z63_SHUTDOWN_CLEANUP=1')
    if target == 'z50ii-c103':
        spec = load_z50ii_module_services_spec(ROOT)
        port_defines.extend(_z50ii_grid_defines(spec))
        port_defines.extend(_z50ii_orientation_defines(spec))
        port_defines.extend(_z50ii_highlight_defines(spec, original))
        port_defines.extend(_z50ii_color_lut_defines(spec, original))
        port_defines.extend(_z50ii_wav_shutter_defines(spec, original))
        port_defines.extend(_z50ii_rec_beep_defines(spec, original))
        port_defines.extend(_z50ii_ui_theme_defines(spec, original))
        port_defines.extend(_z50ii_photo_finish_defines(spec, original))
        port_defines.extend(_z50ii_h265_quality_defines(spec, original))
        port_defines.extend(_z50ii_raw_precapture_defines(spec, original))
        port_defines.extend(_z50ii_af_models_defines(spec, original))
        port_defines.extend(_z50ii_display_scene_defines(spec, original))
        port_defines.extend(_z50ii_imenu_row_defines(spec, original))
        port_defines.extend(_z50ii_battery_hud_defines(spec, original))
        port_defines.extend(_z50ii_gyro_defines(spec, original))
        port_defines.extend(_z50ii_shutter_count_defines(spec, original))
        port_defines.extend(_z50ii_iso_double_defines(spec, original))
        port_defines.extend(_z50ii_face_dpad_defines(spec, original))
        port_defines.extend(_z50ii_spaf_defines(spec, original))
        port_defines.extend(_z50ii_lens_info_defines(spec, original))
        port_defines.extend([
            'Z63_C201_FONT_PTRS_SLOT=UINT64_C(0x0A03036E78)',
            'Z63_C201_FONT_SIZES_SLOT=UINT64_C(0x0A03036E80)',
            'Z63_C201_STOCK_FONT_PTRS=UINT64_C(0x42CE0DF0)',
            'Z63_C201_STOCK_FONT_SIZES=UINT64_C(0x42CE0EB0)',
            'Z63_C201_FONT_CACHE_BASE=UINT64_C(0x0A02F98248)',
            'FX_PORT_MODEL_LABEL_U16=u"机型: Z50II C1.03"',
            'FX_PORT_MODEL_DESC_U16=u"当前 Z50II C1.03 Port 版本"',
            'FX_Z502_ENGLISH_FALLBACK=1',
            # Every module has its own tables, in Pool 0 (General, 11 MiB) + contiguous Pool 1 (Heap, 4 MiB).
            'FX_PORT_SESSION_POOL=UINT64_C(0xa1702b000)',
            'FX_PORT_SESSION_POOL_BYTES=(15u << 20)',
            'FX_PORT_SESSION_HEAP_BEGIN=UINT64_C(0xa17b2b000)',
            'FX_PORT_SESSION_HEAP_BYTES=(4u << 20)',
            'FX_PORT_SESSION_HEAP_BUDGET=(384u << 10)',
            'FX_PORT_SESSION_HEAP_FLOOR=(512u << 10)',
            'Z63_LANG_MENU_SITE=0x405af65c',
            'Z63_LANG_MENU_STOCK=0x340000a0',
            'Z63_LANG_MENU_RESUME=0x405af660',
            'Z63_LANG_MENU_SKIP=0x405af670',
            'Z63_LANG_ALLOW_SITE=0x410b621c',
            'Z63_LANG_ALLOW_STOCK=0x54001360',
            'Z63_LANG_ALLOW_RESUME=0x410b6488',
            'Z63_LANG_ALLOW_SKIP=0x410b6220',
            'Z63_LANG_INIT_SITE=0x410b6bec',
            'Z63_LANG_INIT_STOCK=0x540000e1',
            'Z63_LANG_INIT_RESUME=0x410b6bf0',
            'Z63_LANG_INIT_SKIP=0x410b6c08',
            'Z63_LANG_STOCK_REFRESH=0x410b6bcc',
            'Z63_LANG_PROP_ADDR=0xa03e6f858',
            'Z63_LANG_LOCALE_ADDR=0xa03036dd0',
            'Z63_POWER_RECORD_ADDR=0xa03caedc0',
            'Z63_MM_POOLS=0xa03344590',
            'Z63_MM_GENERAL_BEGIN=0xa1702b000',
            'Z63_MM_POOL_FREE_FN=0x40d311cc',
            'Z63_MM_POOL_LARGEST_FN=0x40d3121c',
            'Z502_LUT_PAIR=1',
            'Z502_TASKS_BLOCKS=UINT64_C(0xa04b44a68)',
            'Z502_TASKS_MARK=UINT64_C(0xa04b418e8)',
        ])
        if boot_report:
            port_defines.extend([
                'Z502_BOOT_REPORT=1',
                'Z502_LUT_PROBE=1',
                'Z502_TASKS_KERNEL=UINT64_C(0xa04b40000)',
                'Z502_TASKS_KERNEL_END=UINT64_C(0xa04b78000)',
            ])
    if port_version:
        port_defines.append(f'FX_PORT_VERSION_STR={json.dumps(port_version)}')
    core, payload = read_core(core_dir.resolve(strict=True))
    out = new_output(destination, overwrite=overwrite)
    # Use the loader's exact original dispatch preimage and verified native ABI.
    site, _ = native_inputs(target, profile, original, out)
    native = out / 'native'
    plan = native_link(target, firmware, native, native_capture=native_capture,
                       sensor_trace=sensor_trace, event_trace=event_trace,
                       application_identity=app_id if m6ga_body_identity else None,
                       port_defines=tuple(port_defines), timeout=timeout)
    if (plan['target'] != target or plan['application_sha256'] != profile['sha256']
        or not 0 < len(plan['routes']) <= 256):
        raise ValueError('native link receipt differs from the requested target')
    objects = native_objects(native, plan)
    source, dispatch, route_count = make_port_source(out, plan, core, original, site,
                                                     application_identity=app_id)
    desc = target_build_descriptor(target)
    z63_ms_sources = (
        'src/platform/z63_c201/module_services/services.c',
        'src/platform/z63_c201/module_services/gates.S',
        'src/platform/z63_c201/module_services/language.c',
        'src/platform/z63_c201/module_services/core/language.c',
        'src/platform/z63_c201/module_services/grid.c',
        'src/platform/z63_c201/module_services/core/grid.c',
        'src/platform/z63_c201/module_services/shutter_sound.c',
        'src/platform/z63_c201/module_services/core/shutter_sound.c',
        'src/platform/z63_c201/module_services/orientation.c',
        'src/platform/z63_c201/module_services/core/video_orientation.c',
        'src/platform/z63_c201/module_services/power_status.c',
        'src/platform/z63_c201/module_services/core/power_status.c',
        'src/platform/z63_c201/module_services/highlight_metering.c',
        'src/platform/z63_c201/module_services/core/highlight_metering.c',
        'src/platform/z63_c201/module_services/af_subjects.c',
        'src/platform/z63_c201/module_services/core/af_subjects.c',
        'src/platform/z63_c201/module_services/subject_prefer.c',
        'src/platform/z63_c201/module_services/core/subject_prefer.c',
        'src/platform/z63_c201/module_services/ui_theme.c',
        'src/platform/z63_c201/module_services/core/ui_theme.c',
        'src/platform/z63_c201/module_services/core/ui_theme_assets.c',
        'src/platform/z63_c201/module_services/record_sound.c',
        'src/platform/z63_c201/module_services/core/record_sound.c',
        'src/platform/z63_c201/module_services/core/record_sound_dsp.c',
        'src/platform/z63_c201/module_services/photo_finish.c',
        'src/platform/z63_c201/module_services/core/photo_finish.c',
        'src/platform/z63_c201/module_services/core/photo_fx_accel.c',
        'src/platform/z63_c201/module_services/display_scene.c',
        'src/platform/z63_c201/module_services/display_scene_gates.S',
        'src/platform/z63_c201/module_services/core/display_scene.c',
        'src/platform/z63_c201/module_services/stabilizer_guide.c',
        'src/platform/z63_c201/module_services/stabilizer_guide_gates.S',
        'src/platform/z63_c201/module_services/core/stabilizer_guide.c',
        'src/platform/z63_c201/module_services/core/stabilizer_guide_draw.c',
        'src/platform/z63_c201/module_services/recording_state.c',
        'src/platform/z63_c201/module_services/recording_state_gates.S',
        'src/platform/z63_c201/module_services/rewrite_port.c',
        'src/platform/z63_c201/module_services/video_rates.c',
        'src/platform/z63_c201/module_services/module_memory.c',
        'src/platform/z63_c201/module_services/core/module_memory.c',
        'src/platform/z63_c201/module_services/rewrite/h265_quality/src/h265_quality_port.c',
        'src/platform/z63_c201/module_services/rewrite/h265_quality/src/h265_quality_rule.c',
        'src/platform/z63_c201/module_services/rewrite/h265_quality/src/h265_quality_state.c',
        'src/platform/z63_c201/module_services/rewrite/prores_grades/src/prores_grades_writer.c',
        'src/platform/z63_c201/module_services/rewrite/prores_grades/src/prores_grades_description.c',
        'src/platform/z63_c201/module_services/rewrite/prores_grades/src/prores_grades_rate.c',
        'src/platform/z63_c201/module_services/rewrite/prores_grades/src/prores_grades_start_stub.S',
    ) if target == 'z63-c201' else ()
    z63_ms_includes = (
        ROOT / 'src/platform/z63_c201/module_services',
        ROOT / 'src/platform/z63_c201/module_services/port_abi',
        ROOT / 'src/platform/z63_c201/module_services/core',
        ROOT / 'src/platform/z63_c201/module_services/rewrite/common',
        ROOT / 'src/platform/z63_c201/module_services/rewrite/h265_quality',
        ROOT / 'src/platform/z63_c201/module_services/rewrite/h265_quality/src',
        ROOT / 'src/platform/z63_c201/module_services/rewrite/prores_grades',
        ROOT / 'src/platform/z63_c201/module_services/rewrite/prores_grades/src',
    ) if target == 'z63-c201' else ()
    z50ii_m2a_sources = (
        'src/platform/z63_c201/z63_ext_gate.c',
        'src/platform/z63_c201/z63_font_runtime.c',
        'src/platform/z63_c201/z63_menu_svc.c',
        'src/platform/z63_c201/z63_plugin_catalog.c',
        'src/platform/z63_c201/z63_core_svcs.c',
        'src/platform/z63_c201/z63_menu_ui.c',
        'src/platform/z63_c201/z63_menu_vg.c',
        'src/platform/z63_c201/z63_menu_vg_call.S',
        'src/platform/z63_c201/z63_menu_text.c',
        'src/platform/z63_c201/z63_features.c',
        'src/platform/z63_c201/module_services/language.c',
        'src/platform/z63_c201/module_services/core/language.c',
        'src/platform/z63_c201/module_services/grid.c',
        'src/platform/z63_c201/module_services/core/grid.c',
        'src/platform/z63_c201/module_services/power_status.c',
        'src/platform/z63_c201/module_services/core/power_status.c',
        'src/platform/z63_c201/module_services/module_memory.c',
        'src/platform/z63_c201/module_services/core/module_memory.c',
        'src/platform/z63_c201/module_services/orientation.c',
        'src/platform/z63_c201/module_services/core/video_orientation.c',
        'src/platform/z63_c201/module_services/gates.S',
        'src/platform/z63_c201/module_services/highlight_metering.c',
        'src/platform/z63_c201/module_services/core/highlight_metering.c',
        'src/platform/z63_c201/module_services/core/lut_table.c',
        'src/platform/z63_c201/module_services/core/color_lut.c',
        'src/platform/z63_c201/module_services/core/lut_preview.c',
        'src/platform/z63_c201/module_services/core/lut_live.c',
        'src/platform/z63_c201/module_services/core/lut_grade.c',
        'src/platform/z63_c201/module_services/core/lut_log.c',
        'src/platform/z50ii_c103/z50ii_color_lut.c',
        'src/platform/z50ii_c103/z50ii_lut_grade.c',
        'src/platform/z63_c201/module_services/wav_shutter.c',
        'src/platform/z63_c201/module_services/rec_beep.c',
        'src/platform/z63_c201/module_services/rec_beep_pcm.c',
        'src/platform/z63_c201/module_services/gyro_z50ii.c',
        'src/platform/z63_c201/module_services/gyro_cal.c',
        'src/platform/z63_c201/module_services/gyro_embed.c',
        'src/platform/z63_c201/module_services/shutter_count.c',
        'src/platform/z63_c201/module_services/iso_double.c',
        'src/platform/z63_c201/module_services/core/face_dpad.c',
        'src/platform/z63_c201/module_services/face_dpad.c',
        'src/platform/z63_c201/module_services/core/spaf.c',
        'src/platform/z63_c201/module_services/spaf.c',
        'src/platform/z63_c201/module_services/core/lens_info.c',
        'src/platform/z50ii_c103/z50ii_lens_info.c',
        'src/platform/z50ii_c103/theme/ui_theme_z50ii.c',
        'src/platform/z50ii_c103/theme/ui_theme_repaint.c',
        'src/platform/z50ii_c103/z50ii_photo_finish.c',
        'src/platform/z63_c201/module_services/core/photo_finish.c',
        'src/platform/z63_c201/module_services/core/photo_fx_accel.c',
        'src/platform/z63_c201/module_services/core/ui_theme.c',
        'src/platform/z63_c201/module_services/core/ui_theme_assets.c',
        'src/platform/z63_c201/module_services/rewrite/h265_quality/src/z502_quality.c',
        'src/platform/z63_c201/module_services/raw_precapture.c',
        'src/platform/z63_c201/module_services/core/raw_precapture.c',
        'src/platform/z63_c201/module_services/af_models_z50ii.c',
        'src/platform/z63_c201/module_services/core/af_models.c',
        'src/platform/z63_c201/module_services/core/af_models_service.c',
        'src/platform/z63_c201/module_services/core/af_models_verify.c',
        'src/platform/z63_c201/module_services/display_scene.c',
        'src/platform/z63_c201/module_services/core/display_scene.c',
        'src/platform/z63_c201/module_services/display_scene_gates.S',
        'src/platform/z50ii_c103/z50ii_imenu_row.c',
        'src/platform/z50ii_c103/z50ii_imenu_draw.c',
        'src/platform/z50ii_c103/z50ii_battery_hud.c',
        *(('src/platform/z63_c201/module_services/boot_report.c',
           'src/platform/z63_c201/module_services/lut_probe.c') if boot_report else ()),
        'src/platform/z63_c201/module_services/core/lut_pair.c',
        'src/platform/z50ii_c103/z50ii_lut_pair.c',
        'src/platform/z50ii_c103/z50ii_power_log.c',
        'src/platform/z50ii_c103/z50ii_ms_gates.S',
        'src/platform/z50ii_c103/z50ii_ms_stubs.c',
        'src/platform/z50ii_c103/z502_fdbg.c',
        'src/platform/z50ii_c103/z502_fdbg_cam.c',
        'src/platform/z50ii_c103/z50ii_cave_pool.c',
        'src/platform/z50ii_c103/z502_hot_reload.c',
    ) if target == 'z50ii-c103' else ()
    z50ii_m2b_includes = (
        ROOT / 'src/platform/z63_c201/module_services',
        ROOT / 'src/platform/z63_c201/module_services/port_abi',
        ROOT / 'src/platform/z63_c201/module_services/core',
        ROOT / 'src/platform/z63_c201/module_services/rewrite/common',
        ROOT / 'src/platform/z63_c201/module_services/rewrite/h265_quality/src',
        native / 'bindings',
    ) if target == 'z50ii-c103' else ()
    port_c_sources = (
        source, 'src/card_boot_native.c', 'src/card_port_install.c',
        'src/card_safe_format.c', 'src/platform/common/port_safe_format_glue.c',
        'src/nvm_guard.c', 'src/platform/common/port_nvm_guard_glue.c',
        *(('src/platform/z63_c201/z63_page_undo.c',) if target in ('z63-c201', 'z50ii-c103') else ()),
        *z63_ms_sources,
        *z50ii_m2a_sources,
    )
    port_c_objs = compile_pie_sources(
        out, 'port', port_c_sources,
        defines=(f'FX_CARD_PORT_ATTACH={desc["card_port_attach"]}', 'FX_CARD_PORT_INPUTS=1', *port_defines),
        includes=(*z63_ms_includes, *z50ii_m2b_includes),
        timeout=timeout,
    )
    all_port_objs = [*port_c_objs, *objects]
    iat_src, imported_core_syms = build_port_iat_source(out, core['exports'], all_port_objs)
    iat_obj = compile_pie_sources(out, 'iat', (iat_src,), timeout=timeout)

    # Pass --undefined on IAT symbols and keep Port routes/entries alive.
    elf, pie, table = link_pie(
        out, 'port', (*all_port_objs, *iat_obj), 'fx_card_port_install',
        flags=(*plan['roots'], '--undefined=fx_core_import_hashes', '--undefined=fx_core_iat'),
        tail_rx='__fx_core_code_begin = 0; __fx_core_code_end = .; __fx_c110_code_end = .;',
        timeout=timeout,
    )

    hashes_off = table['fx_core_import_hashes'][0] if imported_core_syms else 0
    iat_off = table['fx_core_iat'][0] if imported_core_syms else 0
    reloc_bytes = b''.join(struct.pack('<I', off) for off in pie['relocs'])
    patched = bytearray(pie['image']) + bytearray(reloc_bytes)
    # Stamp FxCorePort v2 PIE metadata fields at offset 80..112 before CRC-32!
    struct.pack_into(
        '<8I', patched, 80,
        pie['rx_bytes'], pie['rw_file_bytes'], pie['rw_mem_bytes'],
        len(pie['image']), len(pie['relocs']),
        len(imported_core_syms), hashes_off, iat_off,
    )
    port_crc = zlib.crc32(patched[16:], zlib.crc32(patched[:12])) & 0xffffffff
    struct.pack_into('<I', patched, 12, port_crc)
    image = bytes(patched)

    entries = tuple(table[name][0] for name in ('fx_card_port_install', 'fx_card_port_attach', dispatch, 'fx_port_services'))
    expected = (
        PORT_MAGIC, PORT_ABI, HEADER.size, port_crc,
        bytes.fromhex(app_id), bytes.fromhex(core['core_abi_sha256']),
        pie['rx_bytes'], pie['rw_file_bytes'], pie['rw_mem_bytes'],
        len(pie['image']), len(pie['relocs']),
        len(imported_core_syms), hashes_off, iat_off,
        *entries,
    )
    if HEADER.unpack_from(image) != expected or any(
        pc % 4 or not HEADER.size <= pc <= pie['rx_bytes'] - 4 for pc in entries
    ):
        raise ValueError('linked Port v3 entry table or identity differs')
    for name in PROFILES:
        address, size, kind = table[name]
        # Under -fpie, const profiles with function pointers live in .data.rel.ro
        # (nm kind 'D') inside [0..rx_bytes), which protect_rx locks read-only.
        if kind.upper() not in ('R', 'D') or address % 8 or not size or address + size > pie['rx_bytes']:
            raise ValueError('invalid read-only Port profile ' + name)

    tag = firmware_tag(app_id)
    card = out / 'FENESTRA'
    boot_path = card / boot_filename(app_id)
    path = card / 'PORTS' / (port_target_tag(target, app_id) + '.BIN')
    path.parent.mkdir(parents=True)
    boot_path.write_bytes(payload)
    path.write_bytes(image)
    report = dict(
        target=target,
        firmware_tag=tag,
        port_abi=PORT_ABI,
        pie=True,
        m6ga_body_identity=m6ga_body_identity,
        port_version=port_version,
        boot_report=bool(boot_report),
        core_sha256=core['core_sha256'],
        core_abi_sha256=core['core_abi_sha256'],
        boot_sha256=sha(payload),
        boot_file=boot_path.relative_to(out).as_posix(),
        application_sha256=app_id,
        port_sha256=sha(image),
        port_crc32=port_crc,
        port_bytes=len(image),
        port_rx_bytes=pie['rx_bytes'],
        port_rw_file_bytes=pie['rw_file_bytes'],
        port_rw_mem_bytes=pie['rw_mem_bytes'],
        port_total_mem_bytes=pie['total_mem_bytes'],
        port_reloc_count=len(pie['relocs']),
        port_core_imports=len(imported_core_syms),
        port_capacity=PIE_MAX_BYTES,
        port_file=path.relative_to(out).as_posix(),
        routes=route_count,
        veneer_island_bytes=route_count * 24,
        nor_pointer_redirect=True,
        nor_copy_redirect=True,
        nor_cpu_xip=True,
        nor_global_solid=True,
        safe_format_protection=True,
        nvm_persistence_guard=True,
        nvm_virtual_persistence=True,
    )
    (out / 'build.json').write_text(json.dumps(report, indent=2) + '\n', encoding='ascii')
    return report
