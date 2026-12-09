#!/usr/bin/env python3
# Copyright 2026 Claudhar Project
# Licensed under GPLv3 or any later version
# Refer to the LICENSE.txt file included.
"""Turns one title's transferable shader cache into what claudhar-pipeline-cost takes: a
SPIR-V file per shader and a manifest with a line per distinct pipeline.

The cache is the four files <title id>_vs.vkch, _fs.vkch, _gs.vkch and _pl.vkch in the
user folder's shaders/vulkan/transferable (see ShaderDiskCache in
src/video_core/renderer_vulkan/vk_shader_disk_cache.h, whose entry layout this follows by
hand). Pipelines that differ only in blending, depth or stencil state compile the same
shaders, so one line is written for each combination of shaders and vertex layout, with
how many recorded pipelines it stands for in a comment.

Usage: extract_cache.py <folder with the .vkch files> <title id> <output folder>
The shaders are a game's own code: keep the output out of the repository."""
import ctypes
import ctypes.util
import os
import struct
import sys

# CacheEntryType in vk_shader_disk_cache.h.
VS_CONFIG, VS_PROGRAM, VS_SPIRV, FS_SPIRV, GS_SPIRV, PL_CONFIG = 1, 2, 3, 5, 7, 8

zstd = ctypes.CDLL(ctypes.util.find_library("zstd"))
zstd.ZSTD_getFrameContentSize.restype = ctypes.c_ulonglong
zstd.ZSTD_getFrameContentSize.argtypes = [ctypes.c_char_p, ctypes.c_size_t]
zstd.ZSTD_decompress.restype = ctypes.c_size_t
zstd.ZSTD_decompress.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_char_p,
                                 ctypes.c_size_t]


def decompress(data):
    """One zstd frame, as Common::Compression::DecompressDataZSTD reads it."""
    size = zstd.ZSTD_getFrameContentSize(data, len(data))
    if size > 64 << 20:
        raise ValueError("not a zstd frame with a known size")
    out = ctypes.create_string_buffer(size)
    written = zstd.ZSTD_decompress(out, size, data, len(data))
    if written != size:
        raise ValueError("zstd frame did not decompress")
    return out.raw


def entries(path):
    """Yields (type, id, payload) for each entry of a cache file; nothing if it is missing.
    An entry is a 16-byte header (version 0x42, flags, type, size, id), the payload,
    compressed when flag bit 0 is set, and a 16-byte footer; the size covers all three."""
    if not os.path.exists(path):
        return
    with open(path, "rb") as file:
        data = file.read()
    position = 0
    while position + 32 <= len(data):
        version, flags, kind, size, ident = struct.unpack_from("<BBHIQ", data, position)
        if version != 0x42 or size < 32 or position + size > len(data):
            print(f"warning: {path}: stopped at a bad entry at byte {position}", file=sys.stderr)
            return
        payload = data[position + 16:position + size - 16]
        yield kind, ident, decompress(payload) if flags & 1 else payload
        position += size


# The letter claudhar-pipeline-cost takes for a vertex attribute's 3DS type
# (Pica::PipelineRegs::VertexAttributeFormat): BYTE, UBYTE, SHORT, FLOAT.
TYPES = "busf"

# The first bytes of Pica::Shader::Profile (video_core/shader/generator/profile.h), which a
# cache file's header holds from byte 116: what the driver it was written on offered.
PROFILE = ("accurate_mul", "separable_shaders", "clip_planes", "geometry_shader",
           "custom_border_color", "interlock", "barycentric", "blend_minmax_factor",
           "minus_one_to_one", "logic_op", None, None, None, None, None,
           "spirv_optimizer_off", "spirv_generator")


def describe(header):
    """The build and the driver features a cache file's FileInfoEntry payload records."""
    build = header[84:116].split(b"\0")[0].decode("ascii", "replace")
    flags = [name for name, value in zip(PROFILE, header[116:116 + len(PROFILE)])
             if name and value]
    return f"written by build {build!r} with {', '.join(flags)}"


# Where the VertexLayout starts in a PLConfigEntry payload, by the payload's size. 152 bytes
# is this repository's entry. Azahar 2127 writes 160, with four more bytes before the
# layout; reading those too lets a game's cache from stock Azahar be measured.
LAYOUT_AT = {152: 52, 160: 56}


def vertex_layout(payload):
    """The attr= and bind= words for a PLConfigEntry payload's VertexLayout: two counts, then
    13 bindings of 16 bits, then, 28 bytes in, 16 attributes of 32 bits (VertexBinding and
    VertexAttribute in vk_graphics_pipeline.h)."""
    at = LAYOUT_AT[len(payload)]
    binding_count, attribute_count = struct.unpack_from("<BB", payload, at)
    words = []
    for value in struct.unpack_from(f"<{min(attribute_count, 16)}I", payload, at + 28):
        binding, location = value & 0xF, (value >> 4) & 0xF
        kind, size, offset = (value >> 8) & 7, (value >> 11) & 7, (value >> 14) & 0x7FF
        words.append(f"attr={location}:{TYPES[kind & 3]}{min(max(size, 1), 4)}:{binding}:{offset}")
    for value in struct.unpack_from(f"<{min(binding_count, 13)}H", payload, at + 2):
        binding, fixed, byte_count = value & 0xF, (value >> 4) & 1, value >> 5
        words.append(f"bind={binding}:{byte_count}:{fixed}")
    return " ".join(words)


def main():
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    folder, title, out = sys.argv[1:]
    os.makedirs(out, exist_ok=True)

    def write(name, payload):
        with open(os.path.join(out, name), "wb") as file:
            file.write(payload)

    vs_of_config, have = {}, set()
    for kind, ident, payload in entries(os.path.join(folder, f"{title}_vs.vkch")):
        if kind == VS_CONFIG:
            # VSConfigEntry: version, program entry id, SPIR-V entry id, then the config.
            vs_of_config[ident] = struct.unpack_from("<Q", payload, 16)[0]
            # The configuration and, below, the 3DS program, for claudhar-vs-dump to build
            # the shader again with the current generator.
            write(f"vscfg_{ident:016x}.bin", payload)
        elif kind == VS_PROGRAM:
            write(f"vsprog_{ident:016x}.bin", payload)
        elif kind == VS_SPIRV:
            write(f"vs_{ident:016x}.spv", payload)
            have.add(("vs", ident))
    for stage, spirv_kind in (("fs", FS_SPIRV), ("gs", GS_SPIRV)):
        for kind, ident, payload in entries(os.path.join(folder, f"{title}_{stage}.vkch")):
            if kind == spirv_kind:
                write(f"{stage}_{ident:016x}.spv", payload)
                have.add((stage, ident))

    lines, recorded, missing, origin = {}, 0, 0, "without a header"
    for kind, ident, payload in entries(os.path.join(folder, f"{title}_pl.vkch")):
        if kind == 0 and len(payload) >= 116 + len(PROFILE):
            origin = describe(payload)
        if kind != PL_CONFIG or len(payload) not in LAYOUT_AT:
            continue
        recorded += 1
        # PLConfigEntry: version, then StaticPipelineInfo, which starts with the three
        # shader ids: vertex config, fragment config, geometry config.
        vs_config, fs, gs = struct.unpack_from("<3Q", payload, 8)
        vs = vs_of_config.get(vs_config)
        if ("vs", vs) not in have or ("fs", fs) not in have:
            missing += 1
            continue
        blend = struct.unpack_from("<H", payload, 32)[0]
        words = f"vs=vs_{vs:016x}.spv fs=fs_{fs:016x}.spv"
        if ("gs", gs) in have:
            words += f" gs=gs_{gs:016x}.spv"
        words += f" {vertex_layout(payload)}"
        lines.setdefault(words, [0, 0])
        lines[words][0] += 1
        lines[words][1] |= 1 if blend else 2
    with open(os.path.join(out, "manifest.txt"), "w") as manifest:
        manifest.write(f"# title {title}, {origin}: {recorded} recorded pipelines, "
                       f"{len(lines)} distinct by shaders and vertex layout, {missing} without "
                       f"a cached shader\n")
        for index, (words, (count, blending)) in enumerate(lines.items()):
            # Blending as most of the group has it does not matter to the compile; one that
            # only ever blends is written with blend=1.
            manifest.write(f"p{index:04d} {words} blend={1 if blending == 1 else 0}"
                           f"  # {count} recorded\n")
    print(f"{title}, {origin}: {recorded} recorded pipelines, {len(lines)} distinct, {missing} "
          f"without a cached shader; {len(have)} shaders written to {out}")


if __name__ == "__main__":
    main()
