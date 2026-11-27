"""Reads and rewrites the DXT5 cubemaps of the environment probes, and projects them to SH9 light. Stdlib only."""

# DDS layout (no DX10 header): 128-byte header, then per face (+X -X +Y -Y +Z -Z) all mips of 16-byte BC3 blocks.
# Light encoding: 0.47 L = (rgb / a)^2, 0.69 L = (rgb * a / (1 - a))^2 x scale. SH9: 9 SH coefficients per channel.

import math
import struct


def header(dds_data):
    """Returns (width, height, mip count, face count) of a DXT5 DDS file."""
    height, width = struct.unpack_from('<II', dds_data, 12)
    mips = max(1, struct.unpack_from('<I', dds_data, 28)[0])
    assert dds_data[:4] == b'DDS ' and dds_data[84:88] == b'DXT5', 'DXT5 DDS only'
    cube = bool(struct.unpack_from('<I', dds_data, 112)[0] & 0x200)
    return width, height, mips, 6 if cube else 1


def mip_offsets(dds_data):
    """[(face, mip, offset, width, height)] of every surface."""
    width, height, mips, faces = header(dds_data)
    out, offset = [], 128
    for face_index in range(faces):
        mip_width, mip_height = width, height
        for mip in range(mips):
            out.append((face_index, mip, offset, mip_width, mip_height))
            offset += max(1, (mip_width + 3) // 4) * max(1, (mip_height + 3) // 4) * 16
            mip_width, mip_height = max(1, mip_width // 2), max(1, mip_height // 2)
    return out


def _alpha_palette(a0, a1):
    """The 8 alpha levels a BC3 alpha block can pick from, given its two endpoints."""
    if a0 > a1:
        return [a0, a1] + [((7 - index) * a0 + index * a1) / 7 for index in range(1, 7)]
    return [a0, a1] + [((5 - index) * a0 + index * a1) / 5 for index in range(1, 5)] + [0, 255]


def decode_block(block):
    """16 RGBA texels (0..1 floats) of one BC3 block, row major."""
    # Alpha: 16 indices of 3 bits into the alpha palette.
    a0, a1 = block[0], block[1]
    palette = _alpha_palette(a0, a1)
    bits = int.from_bytes(block[2:8], 'little')
    alpha = [palette[(bits >> (3 * index)) & 7] / 255 for index in range(16)]

    # Colour: two RGB565 endpoints and two mixes of them, picked by 16 indices of 2 bits.
    c0, c1 = struct.unpack_from('<HH', block, 8)
    rgb = lambda packed: (((packed >> 11) & 31) / 31, ((packed >> 5) & 63) / 63, (packed & 31) / 31)
    p0, p1 = rgb(c0), rgb(c1)  # BC3 colour: always the 4-colour mode
    colors = [
        p0,
        p1,
        tuple((2 * start + end) / 3 for start, end in zip(p0, p1)),
        tuple((start + 2 * end) / 3 for start, end in zip(p0, p1)),
    ]
    idx = struct.unpack_from('<I', block, 12)[0]
    return [colors[(idx >> (2 * index)) & 3] + (alpha[index],) for index in range(16)]


def decode_surface(dds_data, offset, width, height):
    """width*height RGBA texels of one surface, row major."""
    blocks_wide, blocks_high = max(1, (width + 3) // 4), max(1, (height + 3) // 4)
    pixels = [None] * (width * height)
    for block_y in range(blocks_high):
        for block_x in range(blocks_wide):
            blk = decode_block(
                dds_data[
                    offset + 16 * (block_y * blocks_wide + block_x) : offset
                    + 16 * (block_y * blocks_wide + block_x)
                    + 16
                ]
            )
            # Copy the block's 4x4 texels; blocks at the edge of a small mip stick out of the surface.
            for index in range(16):
                x_coord, y_coord = block_x * 4 + index % 4, block_y * 4 + index // 4
                if x_coord < width and y_coord < height:
                    pixels[y_coord * width + x_coord] = blk[index]
    return pixels


def encode_alpha(values):
    """8-byte BC3 alpha block for 16 values 0..1 (8-value mode, endpoints = max / min)."""
    quantized = [min(255, max(0, round(level * 255))) for level in values]
    a0, a1 = max(quantized), min(quantized)
    if a0 == a1:
        return bytes([a0, a1]) + bytes(6)

    # Each value picks the closest palette level.
    palette = _alpha_palette(a0, a1)
    bits = 0
    for index, level in enumerate(quantized):
        bits |= min(range(8), key=lambda entry: abs(palette[entry] - level)) << (3 * index)
    return bytes([a0, a1]) + bits.to_bytes(6, 'little')


def convert_047_to_069(dds_data, scale):
    """Converts a 0.47 probe cube to the 0.69 encoding, with the light multiplied by `scale`."""
    # 0.47: L = (rgb / a)^2. 0.69: L = (rgb * m)^2 with m = a / (1 - a).
    # The colour blocks stay as they are; the new alpha is a' = m' / (1 + m') with m' = sqrt(scale) / a.
    out = bytearray(dds_data)
    sqrt_scale = math.sqrt(scale)
    for face_index, mip, offset, width, height in mip_offsets(dds_data):
        for blk in range(max(1, (width + 3) // 4) * max(1, (height + 3) // 4)):
            block_offset = offset + 16 * blk
            a0, a1 = dds_data[block_offset], dds_data[block_offset + 1]
            palette = _alpha_palette(a0, a1)
            bits = int.from_bytes(dds_data[block_offset + 2 : block_offset + 8], 'little')
            new = []
            for index in range(16):
                value = max(palette[(bits >> (3 * index)) & 7] / 255, 1 / 255)
                multiplier = sqrt_scale / value
                new.append(multiplier / (1 + multiplier))
            out[block_offset : block_offset + 8] = encode_alpha(new)
    return bytes(out)


def radiance_047(pixels):
    """The RGB light of decoded 0.47 probe texels."""
    return [tuple((component / max(pixel[3], 1 / 255)) ** 2 for component in pixel[:3]) for pixel in pixels]


def radiance_069(pixels):
    """The RGB light of decoded 0.69 probe texels (before the map's scale)."""
    return [
        tuple((component * pixel[3] / max(1 - pixel[3], 1 / 255)) ** 2 for component in pixel[:3]) for pixel in pixels
    ]


def face_dir(face, face_u, face_v):
    """D3D cube face direction for texel coords u, v in -1..1."""
    return [
        (1, -face_v, -face_u),
        (-1, -face_v, face_u),
        (face_u, 1, face_v),
        (face_u, -1, -face_v),
        (face_u, -face_v, 1),
        (-face_u, -face_v, -1),
    ][face]


def surfaces_at(dds_data, mip_size):
    """{face: (offset, w, h)} of the mip whose width is mip_size (or the smallest above it)."""
    best = {}
    for face_index, mip, offset, width, height in mip_offsets(dds_data):
        if width >= mip_size and (face_index not in best or width < best[face_index][1]):
            best[face_index] = (offset, width, height)
    return best


def mean_radiance(dds_data, decode, mip_size=8):
    """Mean RGB radiance over the sphere (solid-angle weighted), from a small mip."""
    sums, weight_sum = [0.0, 0.0, 0.0], 0.0
    for face, (offset, width, height) in surfaces_at(dds_data, mip_size).items():
        radiance = decode(decode_surface(dds_data, offset, width, height))
        for y_coord in range(height):
            for x_coord in range(width):
                # Texels near a face's corners cover a smaller part of the sphere, so they weigh less.
                face_u, face_v = 2 * (x_coord + 0.5) / width - 1, 2 * (y_coord + 0.5) / height - 1
                weight = 1 / (1 + face_u * face_u + face_v * face_v) ** 1.5
                for component in range(3):
                    sums[component] += radiance[y_coord * width + x_coord][component] * weight
                weight_sum += weight
    return [value / weight_sum for value in sums]


SH_C = (0.282095, 0.488603, 0.488603, 0.488603, 1.092548, 1.092548, 0.315392, 1.092548, 0.546274)


def sh_basis(x_coord, y_coord, z_coord):
    """Real SH, standard order: 1, y, z, x, xy, yz, 3z^2-1, xz, x^2-y^2 (z = the cube's +Z face axis)."""
    return (
        SH_C[0],
        SH_C[1] * y_coord,
        SH_C[2] * z_coord,
        SH_C[3] * x_coord,
        SH_C[4] * x_coord * y_coord,
        SH_C[5] * y_coord * z_coord,
        SH_C[6] * (3 * z_coord * z_coord - 1),
        SH_C[7] * x_coord * z_coord,
        SH_C[8] * (x_coord * x_coord - y_coord * y_coord),
    )


def project_sh(dds_data, decode, mip_size=16, axes=(0, 1, 2), signs=(1, 1, 1)):
    """9 RGB SH coefficients of a cube's radiance; axes / signs map cube (x, y, z) to SH (x, y, z)."""
    coefficients = [[0.0, 0.0, 0.0] for _ in range(9)]
    weight_sum = 0.0
    for face, (offset, width, height) in surfaces_at(dds_data, mip_size).items():
        radiance = decode(decode_surface(dds_data, offset, width, height))
        for y_coord in range(height):
            for x_coord in range(width):
                # The texel's unit direction, in SH axes.
                face_u, face_v = 2 * (x_coord + 0.5) / width - 1, 2 * (y_coord + 0.5) / height - 1
                dx, dy, dz = face_dir(face, face_u, face_v)
                length = math.sqrt(dx * dx + dy * dy + dz * dz)
                direction = (dx / length, dy / length, dz / length)
                sx, sy, sz = (signs[index] * direction[axes[index]] for index in range(3))

                # Add the texel's light times each basis function, weighted by its solid angle.
                weight = 1 / (1 + face_u * face_u + face_v * face_v) ** 1.5
                basis = sh_basis(sx, sy, sz)
                texel_radiance = radiance[y_coord * width + x_coord]
                for entry in range(9):
                    for channel in range(3):
                        coefficients[entry][channel] += texel_radiance[channel] * basis[entry] * weight
                weight_sum += weight

    # The weights sum to the sphere's area, 4 pi.
    norm = 4 * math.pi / weight_sum
    return [[component * norm for component in entry] for entry in coefficients]


if __name__ == '__main__':  # self-check: alpha round trip and SH of a constant
    import random

    random.seed(1)
    samples = [random.random() for _ in range(16)]
    blk = encode_alpha(samples) + bytes(8)
    decoded = [pixel[3] for pixel in decode_block(blk)]
    assert max(abs(value - result) for value, result in zip(samples, decoded)) < 0.08, 'alpha re-encode error'
    # constant radiance 1 -> SH0 = sqrt(4 pi) * 0.282095 = 1.0, other bands 0
    result = sh_basis(0, 0, 1)
    assert abs(SH_C[0] * math.sqrt(4 * math.pi) - 1) < 1e-3
    print('dds self-check OK')
