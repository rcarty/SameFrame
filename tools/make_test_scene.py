#!/usr/bin/env python3
"""Writes assets/materials.glb, the scene that the gltf demo draws by default."""

import json
import math
import struct
import sys
import zlib

buffer = bytearray()
gltf = {
    "asset": {"version": "2.0", "generator": "make_test_scene.py"},
    "scene": 0,
    "scenes": [{"nodes": []}],
    "nodes": [],
    "meshes": [],
    "materials": [],
    "textures": [],
    "images": [],
    "samplers": [{"magFilter": 9729, "minFilter": 9987}, {"magFilter": 9728, "minFilter": 9984}],
    "accessors": [],
    "bufferViews": [],
}


def add(name, item):
    gltf[name].append(item)
    return len(gltf[name]) - 1


def add_view(data):
    while len(buffer) % 4:
        buffer.append(0)
    offset = len(buffer)
    buffer.extend(data)
    return add("bufferViews", {"buffer": 0, "byteOffset": offset, "byteLength": len(data)})


def add_floats(rows, kind):
    view = add_view(b"".join(struct.pack(f"<{len(row)}f", *row) for row in rows))
    item = {"bufferView": view, "componentType": 5126, "count": len(rows), "type": kind}
    if kind == "VEC3":
        columns = [struct.unpack("<3f", struct.pack("<3f", *c)) for c in zip(*[iter(sum(map(list, rows), []))] * 3)]
        item["min"] = [min(c[i] for c in columns) for i in range(3)]
        item["max"] = [max(c[i] for c in columns) for i in range(3)]
    return add("accessors", item)


def add_indices(values):
    view = add_view(struct.pack(f"<{len(values)}H", *values))
    return add("accessors", {"bufferView": view, "componentType": 5123, "count": len(values), "type": "SCALAR"})


def add_texture(size, pixel, sampler=0):
    rows = b"".join(b"\0" + bytes(v for x in range(size) for v in pixel(x, y)) for y in range(size))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">2I5B", size, size, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b"")
    image = add("images", {"bufferView": add_view(png), "mimeType": "image/png"})
    return {"index": add("textures", {"source": image, "sampler": sampler})}


def material(name, color, metallic, roughness, **extra):
    pbr = {"baseColorFactor": color, "metallicFactor": metallic, "roughnessFactor": roughness}
    pbr.update(extra.pop("pbr", {}))
    return add("materials", {"name": name, "pbrMetallicRoughness": pbr, **extra})


def mesh(attributes, indices, material_index):
    return add("meshes", {"primitives": [{"attributes": attributes, "indices": indices, "material": material_index}]})


def node(root=True, **item):
    index = add("nodes", item)
    if root:
        gltf["scenes"][0]["nodes"].append(index)
    return index


def sphere(rings, segments):
    normals, uvs, indices = [], [], []
    for r in range(rings + 1):
        for s in range(segments + 1):
            a, b = math.pi * r / rings, 2 * math.pi * s / segments
            normals.append((math.sin(a) * math.sin(b), math.cos(a), math.sin(a) * math.cos(b)))
            uvs.append((s / segments, r / rings))
    for r in range(rings):
        for s in range(segments):
            a = r * (segments + 1) + s
            b = a + segments + 1
            if r > 0:
                indices += [a, b, a + 1]
            if r < rings - 1:
                indices += [a + 1, b, b + 1]
    shared = add_floats(normals, "VEC3")
    return {"POSITION": shared, "NORMAL": shared, "TEXCOORD_0": add_floats(uvs, "VEC2")}, add_indices(indices)


def box():
    positions, normals, uvs, indices = [], [], [], []
    for axis in range(3):
        for side in (1, -1):
            n = [0, 0, 0]
            n[axis] = side
            u = [0, 0, 0]
            u[(axis + (1 if side > 0 else 2)) % 3] = 1
            v = [n[(i + 1) % 3] * u[(i + 2) % 3] - n[(i + 2) % 3] * u[(i + 1) % 3] for i in range(3)]
            first = len(positions)
            for x, y in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
                positions.append([n[i] + u[i] * x + v[i] * y for i in range(3)])
                normals.append(n)
                uvs.append(((x + 1) / 2, (1 - y) / 2))
            indices += [first + i for i in (0, 1, 2, 0, 2, 3)]
    return positions, normals, uvs, indices


def quad(repeat):
    return {
        "POSITION": add_floats([(-1, -1, 0), (1, -1, 0), (1, 1, 0), (-1, 1, 0)], "VEC3"),
        "NORMAL": add_floats([(0, 0, 1)] * 4, "VEC3"),
        "TANGENT": add_floats([(1, 0, 0, 1)] * 4, "VEC4"),
        "TEXCOORD_0": add_floats([(0, repeat), (repeat, repeat), (repeat, 0), (0, 0)], "VEC2"),
    }, add_indices([0, 1, 2, 0, 2, 3])


def studs(x, y):
    # round bumps, four across
    u, v = (x % 32 - 15.5) / 14, (y % 32 - 15.5) / 14
    if u * u + v * v >= 1:
        return 128, 128, 255, 255
    n = (u * 0.8, -v * 0.8, math.sqrt(1 - 0.64 * (u * u + v * v)))
    return (*(round((c * 0.5 + 0.5) * 255) for c in n), 255)


def checker(x, y):
    value = 200 if (x // 32 + y // 32) % 2 else 110
    return value, value, value, 255


def holes(x, y):
    inside = (x % 16 - 7.5) ** 2 + (y % 16 - 7.5) ** 2 < 30
    return 90, 170, 80, 0 if inside else 255


def stripes(x, y):
    on = (x + y) // 8 % 2
    return (255, 120, 30, 255) if on else (0, 0, 0, 255)


ball, ball_indices = sphere(24, 48)
for row, (color, metallic) in enumerate((([0.95, 0.65, 0.3, 1], 1), ([0.7, 0.06, 0.05, 1], 0))):
    for i in range(5):
        index = material(f"ball {row} {i}", color, metallic, 0.05 + 0.2375 * i)
        node(mesh=mesh(ball, ball_indices, index), translation=[(i - 2) * 1.1, 0.5 + row * 1.1, 0], scale=[0.5] * 3)

square, square_indices = quad(4)
floor = material("floor", [1, 1, 1, 1], 0, 0.6, pbr={"baseColorTexture": add_texture(64, checker)})
half = math.sqrt(0.5)
node(mesh=mesh(square, square_indices, floor), rotation=[-half, 0, 0, half], scale=[4, 4, 4])

positions, normals, uvs, box_indices = box()
block = {
    "POSITION": add_floats(positions, "VEC3"),
    "NORMAL": add_floats(normals, "VEC3"),
    "TEXCOORD_0": add_floats(uvs, "VEC2"),
}
block_indices = add_indices(box_indices)
bumps = add_texture(128, studs)
studded = mesh(block, block_indices, material("studs", [0.25, 0.4, 0.75, 1], 0, 0.35, normalTexture=bumps))
# the second one is mirrored, and both should look lit from the same side
left = node(root=False, mesh=studded, translation=[-1.4, 0, 0], rotation=[0, math.sin(0.3), 0, math.cos(0.3)])
right = node(root=False, mesh=studded, translation=[1.4, 0, 0], scale=[-1, 1, 1])
node(children=[left, right], translation=[0, 0.5, 1.8], scale=[0.5] * 3)

# no normals, so the loader has to make flat ones
flat = {"POSITION": block["POSITION"], "TEXCOORD_0": block["TEXCOORD_0"]}
glow = add_texture(64, stripes, 1)
glowing = material("glow", [0.1, 0.1, 0.1, 1], 0, 0.8, emissiveTexture=glow, emissiveFactor=[1, 1, 1])
node(mesh=mesh(flat, block_indices, glowing), translation=[0, 0.4, 1.9], scale=[0.25, 0.4, 0.25])

panel, panel_indices = quad(1)
cutout = {"baseColorTexture": add_texture(64, holes)}
mask = material("mask", [1, 1, 1, 1], 0, 0.7, pbr=cutout, alphaMode="MASK", doubleSided=True)
node(mesh=mesh(panel, panel_indices, mask), translation=[-2.6, 0.8, 1.6], rotation=[0, 0.38, 0, 0.92], scale=[0.8] * 3)
for x, color in ((2.3, [0.1, 0.6, 0.9, 0.4]), (2.8, [0.9, 0.3, 0.1, 0.4])):
    glass = material("glass", color, 0, 0.1, alphaMode="BLEND", doubleSided=True)
    node(mesh=mesh(panel, panel_indices, glass), translation=[x, 0.8, 1.6 + x - 2.3], scale=[0.6, 0.8, 1])

while len(buffer) % 4:
    buffer.append(0)
gltf["buffers"] = [{"byteLength": len(buffer)}]
text = json.dumps(gltf, separators=(",", ":")).encode()
text += b" " * (-len(text) % 4)
with open(sys.argv[1] if len(sys.argv) > 1 else "assets/materials.glb", "wb") as file:
    file.write(struct.pack("<4s2I", b"glTF", 2, 28 + len(text) + len(buffer)))
    file.write(struct.pack("<I4s", len(text), b"JSON") + text)
    file.write(struct.pack("<I4s", len(buffer), b"BIN\0") + buffer)
