#!/usr/bin/env python3
"""Writes the Bluetooth protocol for the firmware and the three SDKs from one file, protocol.json.

    python3 protocol/generate.py           after a change to protocol.json: writes the four files again
    python3 protocol/generate.py --check   changes nothing, fails if one of the four does not match

Needs Python 3 and, to lay out the Dart file, the `dart` command that comes with Flutter."""
import json
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
NOTE = 'Generated from protocol/protocol.json. Do not edit.'

# type in protocol.json: bytes, C, Python's struct, Dart's ByteData
TYPES = {
    'u8': (1, 'uint8_t', 'B', 'Uint8({at}{value})'),
    'u16': (2, 'uint16_t', 'H', 'Uint16({at}{value}, Endian.little)'),
    'i16': (2, 'int16_t', 'h', 'Int16({at}{value}, Endian.little)'),
    'u32': (4, 'uint32_t', 'I', 'Uint32({at}{value}, Endian.little)'),
}
# group in protocol.json: prefix in C, class in Python and JavaScript, class in Dart
GROUPS = {
    'commands': ('CMD', 'Cmd', 'Cmd'),
    'events': ('EVT', 'Evt', 'Evt'),
    'status': ('ST', 'Status', 'Status'),
    'ecg_states': ('ECG', 'EcgState', 'EcgState'),
    'spo2_states': ('SPO2', 'Spo2State', 'Spo2State'),
    'raw_kinds': ('RAW', 'RawKind', 'RawKind'),
    'stream_bits': ('STREAM', 'Stream', 'StreamBit'),
    'flags': ('FLAG', 'Flag', 'Flag'),
}
NAMED_IN_DART = ('status', 'ecg_states', 'spo2_states')  # the app shows these as words


def size(fields):
    return sum(TYPES[kind][0] for _, kind in fields)


def places(fields):
    """each field with the byte it starts at"""
    at = 0
    for name, kind in fields:
        yield name, kind, at
        at += TYPES[kind][0]


def c_header(p, uuids):
    out = [f'/* {NOTE} */', '#pragma once', '#include <stdint.h>', '#include <string.h>']
    out += [f'#define LP0_PROTOCOL {p["version"]}', f'#define LP0_MAX_PAYLOAD {p["max_payload"]}', f'#define LP0_REPLY {p["reply_bit"]}']
    for group, (prefix, _, _) in GROUPS.items():
        out.append('enum {' + ', '.join(f'LP0_{prefix}_{k}={v}' for k, v in p[group].items()) + '};')
    for name, uuid in uuids.items():
        out.append(f'#define LP0_UUID_{name.upper()} ' + ', '.join('0x' + part for part in uuid.split('-')))
    for name, fields in p['structs'].items():
        low = name.lower()
        out.append('typedef struct {' + ' '.join(f'{TYPES[kind][1]} {field};' for field, kind in fields) + f'}} lp0_{low}_t;')
        out.append(f'#define LP0_{name}_SIZE {size(fields)}')
        out.append(f'static inline void lp0_{low}_pack(const lp0_{low}_t *v, uint8_t *o) {{')
        for field, kind, at in places(fields):
            out += [f'    o[{at + i}] = (uint8_t)((uint32_t)v->{field} >> {8 * i});' for i in range(TYPES[kind][0])]
        out.append('}')
    return '\n'.join(out) + '\n'


def python(p, uuids):
    out = [f'"""{NOTE}"""', f'VERSION={p["version"]}', f'MAX_PAYLOAD={p["max_payload"]}', f'REPLY={p["reply_bit"]}']
    out += [f'UUID_{name.upper()}="{uuid}"' for name, uuid in uuids.items()]
    for group, (_, cls, _) in GROUPS.items():
        out += ['', f'class {cls}:'] + [f'    {k}={v}' for k, v in p[group].items()]
    structs = {name: ('<' + ''.join(TYPES[kind][2] for _, kind in fields), [field for field, _ in fields]) for name, fields in p['structs'].items()}
    return '\n'.join(out + ['', f'STRUCTS={structs!r}']) + '\n'


def javascript(p, uuids):
    out = [f'// {NOTE}', f'export const VERSION={p["version"]}, MAX_PAYLOAD={p["max_payload"]}, REPLY={p["reply_bit"]};', f'export const UUID={json.dumps(uuids)};']
    out += [f'export const {cls}={json.dumps(p[group])};' for group, (_, cls, _) in GROUPS.items()]
    return '\n'.join(out + [f'export const STRUCTS={json.dumps(p["structs"])};']) + '\n'


def upper_camel(name):
    return ''.join(word.capitalize() for word in name.split('_'))


def lower_camel(name):
    return upper_camel(name)[0].lower() + upper_camel(name)[1:]


def dart(p, uuids):
    out = [f'// {NOTE}', "import 'dart:typed_data';", '', f'const int protocolVersion = {p["version"]};', f'const int maxPayload = {p["max_payload"]};', f'const int replyBit = {p["reply_bit"]};']
    out += [f"const String uuid{name.capitalize()} = '{uuid}';" for name, uuid in uuids.items()]
    for group, (_, _, cls) in GROUPS.items():
        out += ['', f'abstract final class {cls} {{'] + [f'  static const int {lower_camel(k)} = {v};' for k, v in p[group].items()]
        if group in NAMED_IN_DART:
            out += ['  static const Map<int, String> names = {'] + [f"    {v}: '{k}'," for k, v in p[group].items()] + ['  };']
        out.append('}')
    for name, fields in p['structs'].items():
        cls, rows = upper_camel(name), list(places(fields))
        out += ['', f'class {cls} {{', f'  const {cls}({{'] + [f'    required this.{lower_camel(f)},' for f, _ in fields] + ['  });', '']
        out += [f'  /// Reads the first {size(fields)} bytes.', f'  factory {cls}.unpack(Uint8List bytes) {{', '    final d = ByteData.sublistView(bytes, 0, size);', f'    return {cls}(']
        out += [f'      {lower_camel(f)}: d.get{TYPES[k][3].format(at=at, value="")},' for f, k, at in rows] + ['    );', '  }', '', f'  static const int size = {size(fields)};', '']
        out += ['  Uint8List pack() {', '    final d = ByteData(size);']
        out += [f'    d.set{TYPES[k][3].format(at=at, value=", " + lower_camel(f))};' for f, k, at in rows] + ['    return d.buffer.asUint8List();', '  }', '']
        out += [f'  final int {lower_camel(f)};' for f, _ in fields] + ['}']
    return dart_format('\n'.join(out) + '\n')


def dart_format(text):
    if not shutil.which('dart'):
        sys.exit('The `dart` command is missing. It comes with Flutter: https://docs.flutter.dev/get-started. Nothing was written.')
    with tempfile.TemporaryDirectory() as folder:
        file = Path(folder) / 'protocol.dart'
        file.write_text(text, encoding='utf-8')
        subprocess.run([shutil.which('dart'), 'format', '-l', '160', '--language-version=latest', str(file)], check=True, stdout=subprocess.DEVNULL)
        return file.read_text(encoding='utf-8')


def main():
    if sys.argv[1:] not in ([], ['--check']):
        sys.exit(__doc__)
    p = json.loads((ROOT / 'protocol/protocol.json').read_text(encoding='utf-8'))
    uuids = {name: p['uuid_base'] % number for name, number in p['uuids'].items()}
    files = {
        'firmware/core/lp0_protocol.h': c_header(p, uuids),
        'sdk/python/loop0/protocol.py': python(p, uuids),
        'sdk/js/protocol.js': javascript(p, uuids),
        'sdk/dart/lib/src/protocol.dart': dart(p, uuids),
    }
    old = [name for name, text in files.items() if (ROOT / name).read_text(encoding='utf-8') != text]
    if sys.argv[1:]:
        sys.exit('Run protocol/generate.py: ' + ', '.join(old) if old else print(f'protocol {p["version"]}: all four files match protocol.json'))
    for name in old:
        (ROOT / name).write_bytes(files[name].encode())  # bytes: the same line endings on every system
    print('written: ' + ', '.join(old) if old else 'nothing to change')


if __name__ == '__main__':
    main()
