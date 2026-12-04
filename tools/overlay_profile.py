"""Atlantis overlay recipe: the code modules in OVERLAY.BIN and where they run.

OVERLAY.BIN (disc lba 309) holds 21 modules (front end, levels, ...), each starting on a sector
boundary with a u32 module number (9, 10, ...) and the module's text table ("NOT-ENABLED", the
level's messages), followed by its code. The boot exe lists each module's absolute disc sector in a
table of 8-byte records at 0x8008C820 (u32, u32 sector). The game reads a module to 0x8009DCB8 (the
last 0x348 bytes of the exe image and the free RAM after it) and runs it there: the front end's own
JAL targets land on its prologues at that base, and the mansion level was matched live in RAM
(session 2). The loader reads a fixed length, so bytes of the following modules come along unused.
A 22nd block at file 0x50000 (module 30) is data, not in the table, and is not compiled.

  make   <OVERLAY.BIN> <boot exe> <out.json>   write recipe/overlays.json (addresses + hashes)
  build  <recipe> <out.json> [disc sha256]     psxrecomp AOT profile for a build

The recipe holds addresses, sizes and SHA-256 digests only: no game bytes. Every module's bytes
must match the recipe's digest at build time, and the runtime runs native overlay code only when
live RAM matches it byte for byte.
"""
import hashlib, json, struct, sys

FILE = 'OVERLAY.BIN'
FILE_LBA = 309
LOAD_ADDR = 0x8009DCB8
TABLE_ADDR = 0x8008C820   # in the boot exe: 8-byte records, sector in the second word
EXE_LOAD = 0x80010000
# Table entries that hold text only (one sector, no code): nothing to compile.
EXCLUDED = {1: 'module 10, text only', 16: 'module 25, text only'}


def module_sectors(exe, file_size):
    body = exe[0x800:]
    out = []
    p = TABLE_ADDR - EXE_LOAD
    while True:
        sector = struct.unpack_from('<I', body, p + 4)[0]
        if not FILE_LBA <= sector < FILE_LBA + file_size // 2048:
            break
        out.append(sector - FILE_LBA)
        p += 8
    if len(out) != 21 or out[0] != 0 or out != sorted(out):
        raise ValueError('overlay table in the boot exe is not the supported layout')
    return out


def make(ovl_path, exe_path, out):
    data = open(ovl_path, 'rb').read()
    exe = open(exe_path, 'rb').read()
    secs = module_sectors(exe, len(data))
    ends = secs[1:] + [0x50000 // 2048]
    recipe = {'schema': 1, 'file': FILE, 'file_sha256': hashlib.sha256(data).hexdigest(),
              'load_addr': hex(LOAD_ADDR), 'members': []}
    for i, (s, e) in enumerate(zip(secs, ends)):
        if i in EXCLUDED:
            continue
        offset, length = s * 2048, (e - s) * 2048
        body = data[offset:offset + length]
        if body[4:15] != b'NOT-ENABLED':
            raise ValueError(f'module {i} does not start with its text table')
        recipe['members'].append({'index': i, 'module': struct.unpack_from('<I', body)[0],
                                  'file_offset': hex(offset), 'size': hex(length),
                                  'load_addr': hex(LOAD_ADDR), 'sha256': hashlib.sha256(body).hexdigest()})
    json.dump(recipe, open(out, 'w'), indent=1)


def build(recipe_path, out, game_id='SCES-03533', disc_sha256=''):
    recipe = json.load(open(recipe_path))
    images = []
    for m in recipe['members']:
        # 'address'/'base' only name the extent: modules of one size at one link address need
        # distinct names (as in Shaolin's recipe).
        tag = hex(0x10000000 + int(m['file_offset'], 16))
        images.append({'method': 'fixed_address_extents', 'extents': [{
            'file': recipe['file'], 'file_offset': m['file_offset'], 'base': tag,
            'address': tag, 'size': m['size'], 'load_addr': m['load_addr'],
            'sha256': m['sha256'], 'entries': [], 'allow_missing': True}]})
    profile = {'schema': 'psxrecomp AOT methods v1', 'game_id': game_id,
               'disc_hashes': {'sha256': disc_sha256}, 'expected_records': len(images),
               'strict_bounds': True, 'static_output': 'overlays/overlays_static.c', 'images': images}
    json.dump(profile, open(out, 'w'), indent=1)


if __name__ == '__main__':
    if sys.argv[1] == 'make':
        make(sys.argv[2], sys.argv[3], sys.argv[4])
    elif sys.argv[1] == 'build':
        build(sys.argv[2], sys.argv[3], disc_sha256=sys.argv[4] if len(sys.argv) > 4 else '')
