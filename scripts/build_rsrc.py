"""Compiles application icons, manifest, and version metadata directly into a PE/COFF .o resource object.

Supports x86_64 (AMD64), aarch64 (ARM64), and i686 targets so builds succeed
with Clang/lld even when windres/rc.exe is not installed locally.
"""

import argparse
import os
import struct


MACHINE_TYPES = {
    "x64": (0x8664, 0x0003),      # IMAGE_FILE_MACHINE_AMD64, IMAGE_REL_AMD64_ADDR32NB
    "x86_64": (0x8664, 0x0003),
    "arm64": (0xAA64, 0x0002),    # IMAGE_FILE_MACHINE_ARM64, IMAGE_REL_ARM64_ADDR32NB
    "aarch64": (0xAA64, 0x0002),
    "x86": (0x014C, 0x0007),      # IMAGE_FILE_MACHINE_I386, IMAGE_REL_I386_DIR32NB
    "i686": (0x014C, 0x0007),
}

RT_ICON = 3
RT_GROUP_ICON = 14
RT_VERSION = 16
RT_MANIFEST = 24
LANG_ENGLISH_US = 0x0409


def pad4(buf: bytearray) -> None:
    while len(buf) % 4 != 0:
        buf.append(0)


def parse_ico(path: str, start_icon_id: int) -> tuple[bytes, list[tuple[int, bytes]], int]:
    data = open(path, "rb").read()
    reserved, img_type, count = struct.unpack_from("<HHH", data, 0)
    if reserved != 0 or img_type != 1:
        raise ValueError(f"Invalid ICO header in {path}")

    grp = bytearray(struct.pack("<HHH", 0, 1, count))
    icons = []
    next_id = start_icon_id
    for i in range(count):
        w, h, color_cnt, rsv, planes, bpp, bytes_in_res, img_off = struct.unpack_from(
            "<BBBBHHII", data, 6 + i * 16
        )
        img_bytes = data[img_off : img_off + bytes_in_res]
        grp.extend(struct.pack("<BBBBHHIH", w, h, color_cnt, rsv, planes, bpp, bytes_in_res, next_id))
        icons.append((next_id, img_bytes))
        next_id += 1
    return bytes(grp), icons, next_id


def encode_wstr(s: str) -> bytes:
    return (s + "\x00").encode("utf-16-le")


def vs_block(key: str, val_bytes: bytes, wtype: int, children: list[bytes] | None = None) -> bytes:
    buf = bytearray(struct.pack("<HHH", 0, len(val_bytes) if wtype == 0 else len(val_bytes) // 2, wtype))
    buf.extend(encode_wstr(key))
    pad4(buf)
    if val_bytes:
        buf.extend(val_bytes)
        pad4(buf)
    if children:
        for ch in children:
            buf.extend(ch)
            pad4(buf)
    struct.pack_into("<H", buf, 0, len(buf))
    return bytes(buf)


def build_version_info(version: tuple[int, int, int, int]) -> bytes:
    major, minor, patch, build = version
    ver_str = f"{major}.{minor}.{patch}.{build}"
    fixed = struct.pack(
        "<IIIIIIIIIIIII",
        0xFEEF04BD,
        0x00010000,
        (major << 16) | minor,
        (patch << 16) | build,
        (major << 16) | minor,
        (patch << 16) | build,
        0x3F,
        0x0,
        0x00040004,  # VOS_NT_WINDOWS32
        0x00000001,  # VFT_APP
        0x0,
        0x0,
        0x0,
    )
    kv_pairs = [
        ("CompanyName", "Dev-StudioCode"),
        ("FileDescription", "Voicemeeter Auto Output Select"),
        ("FileVersion", ver_str),
        ("InternalName", "VoicemeeterAutoOutputSelect"),
        ("LegalCopyright", "Copyright (c) 2026 Dev-StudioCode (MIT)"),
        ("OriginalFilename", "VoicemeeterAutoOutputSelect.exe"),
        ("ProductName", "Voicemeeter Auto Output Select"),
        ("ProductVersion", ver_str),
    ]
    strings = [vs_block(k, encode_wstr(v), 1) for k, v in kv_pairs]
    lang_tbl = vs_block("040904b0", b"", 1, strings)
    str_info = vs_block("StringFileInfo", b"", 1, [lang_tbl])
    var_entry = vs_block("Translation", struct.pack("<HH", 0x0409, 1200), 0)
    var_info = vs_block("VarFileInfo", b"", 1, [var_entry])
    return vs_block("VS_VERSION_INFO", fixed, 0, [str_info, var_info])


def build_rsrc_coff(arch: str, resources: dict[int, dict[int, dict[int, bytes]]]) -> bytes:
    machine, reloc_type = MACHINE_TYPES[arch.lower()]

    # First layout the 3-level Resource Directory Tree + Data Entries + Payloads in .rsrc$01
    buf = bytearray()
    reloc_offsets: list[int] = []
    data_entry_positions: list[tuple[int, bytes]] = []

    def write_dir_header(num_id: int) -> int:
        pos = len(buf)
        buf.extend(struct.pack("<IIHHHH", 0, 0, 0, 0, 0, num_id))
        return pos

    sorted_types = sorted(resources.keys())
    root_off = write_dir_header(len(sorted_types))
    root_entries_off = len(buf)
    buf.extend(b"\x00" * (8 * len(sorted_types)))

    type_dirs: list[tuple[int, int, dict[int, dict[int, bytes]]]] = []
    for idx, rtype in enumerate(sorted_types):
        ids_map = resources[rtype]
        id_dir_off = len(buf)
        struct.pack_into("<II", buf, root_entries_off + idx * 8, rtype, 0x80000000 | id_dir_off)
        sorted_ids = sorted(ids_map.keys())
        write_dir_header(len(sorted_ids))
        id_entries_off = len(buf)
        buf.extend(b"\x00" * (8 * len(sorted_ids)))
        type_dirs.append((id_entries_off, len(sorted_ids), ids_map))

    lang_dirs: list[tuple[int, int, bytes]] = []
    for id_entries_off, _, ids_map in type_dirs:
        for idx, rid in enumerate(sorted(ids_map.keys())):
            langs_map = ids_map[rid]
            lang_dir_off = len(buf)
            struct.pack_into("<II", buf, id_entries_off + idx * 8, rid, 0x80000000 | lang_dir_off)
            sorted_langs = sorted(langs_map.keys())
            write_dir_header(len(sorted_langs))
            lang_entries_off = len(buf)
            buf.extend(b"\x00" * (8 * len(sorted_langs)))
            for lidx, lid in enumerate(sorted_langs):
                lang_dirs.append((lang_entries_off + lidx * 8, lid, langs_map[lid]))

    pad4(buf)
    for lang_entry_off, lid, payload in lang_dirs:
        data_entry_off = len(buf)
        struct.pack_into("<II", buf, lang_entry_off, lid, data_entry_off)
        # IMAGE_RESOURCE_DATA_ENTRY: DataRVA (patched later + reloc), Size, CodePage, Reserved
        reloc_offsets.append(data_entry_off)
        data_entry_positions.append((data_entry_off, payload))
        buf.extend(struct.pack("<IIII", 0, len(payload), 0, 0))

    pad4(buf)
    for data_entry_off, payload in data_entry_positions:
        payload_off = len(buf)
        struct.pack_into("<I", buf, data_entry_off, payload_off)
        buf.extend(payload)
        pad4(buf)

    # Relocations referencing the ".rsrc$01" section symbol (symbol index 0)
    relocs = bytearray()
    for roff in reloc_offsets:
        relocs.extend(struct.pack("<IIH", roff, 0, reloc_type))

    # Build COFF object header + 1 section (".rsrc$01") + 1 section symbol
    # Characteristics: CNT_INITIALIZED_DATA | MEM_READ = 0x40000040
    num_sections = 1
    sec_hdr_size = 40
    coff_hdr_size = 20
    raw_ptr = coff_hdr_size + sec_hdr_size
    reloc_ptr = raw_ptr + len(buf)
    symtab_ptr = reloc_ptr + len(relocs)

    coff_hdr = struct.pack(
        "<HHIIIHH",
        machine,
        num_sections,
        0,
        symtab_ptr,
        1,
        0,
        0,
    )
    sec_name = b".rsrc$01"
    sec_hdr = struct.pack(
        "<8sIIIIIIHHI",
        sec_name,
        0,
        0,
        len(buf),
        raw_ptr,
        reloc_ptr,
        0,
        len(relocs) // 10,
        0,
        0x40000040,
    )
    # 18-byte COFF symbol for section ".rsrc$01" (IMAGE_SYM_CLASS_STATIC = 3)
    sym = struct.pack("<8sIhBB", sec_name, 0, 1, 0, 3) + b"\x00" * 2
    sym = sym[:18]
    strtab = struct.pack("<I", 4)

    return coff_hdr + sec_hdr + bytes(buf) + bytes(relocs) + sym + strtab


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--arch", required=True, choices=["x64", "x86_64", "arm64", "aarch64", "x86", "i686"])
    parser.add_argument("--out", required=True)
    args = parser.parse_args()

    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    media = os.path.join(root, "media")
    manifest_path = os.path.join(root, "resources", "app.manifest")

    resources: dict[int, dict[int, dict[int, bytes]]] = {
        RT_ICON: {},
        RT_GROUP_ICON: {},
        RT_VERSION: {1: {LANG_ENGLISH_US: build_version_info((1, 0, 0, 0))}},
        RT_MANIFEST: {1: {LANG_ENGLISH_US: open(manifest_path, "rb").read()}},
    }

    next_icon_id = 1
    for res_id, icon_file in [
        (101, "icon.ico"),
        (102, "icon_warning.ico"),
        (103, "icon_paused.ico"),
    ]:
        grp_bytes, icons, next_icon_id = parse_ico(os.path.join(media, icon_file), next_icon_id)
        resources[RT_GROUP_ICON][res_id] = {LANG_ENGLISH_US: grp_bytes}
        for sub_id, sub_bytes in icons:
            resources[RT_ICON][sub_id] = {LANG_ENGLISH_US: sub_bytes}

    obj_bytes = build_rsrc_coff(args.arch, resources)
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "wb") as f:
        f.write(obj_bytes)
    print(f"Built {args.arch} resource object: {args.out} ({len(obj_bytes)} bytes)")


if __name__ == "__main__":
    main()
