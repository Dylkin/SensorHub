import json
import struct
from pathlib import Path

root = Path(__file__).resolve().parent.parent
model_path = root / "enclosure-layout.glb"
preview_path = root / "enclosure-layout.preview.png"

data = model_path.read_bytes()
magic, version, declared_length = struct.unpack_from("<4sII", data, 0)
if magic != b"glTF" or version != 2 or declared_length != len(data):
    raise ValueError("Invalid GLB header")

json_length, json_type = struct.unpack_from("<I4s", data, 12)
if json_type != b"JSON":
    raise ValueError("Missing GLB JSON chunk")
model = json.loads(data[20:20 + json_length])
accessors = model.get("accessors", [])
meshes = model.get("meshes", [])
triangles = 0
for mesh in meshes:
    for primitive in mesh.get("primitives", []):
        mode = primitive.get("mode", 4)
        if mode != 4:
            continue
        if "indices" in primitive:
            triangles += accessors[primitive["indices"]]["count"] // 3
        elif "POSITION" in primitive.get("attributes", {}):
            triangles += accessors[primitive["attributes"]["POSITION"]]["count"] // 3

position_accessors = {
    primitive["attributes"]["POSITION"]
    for mesh in meshes
    for primitive in mesh.get("primitives", [])
    if "POSITION" in primitive.get("attributes", {})
}
mins = []
maxs = []
for index in position_accessors:
    accessor = accessors[index]
    if "min" in accessor and "max" in accessor:
        mins.append(accessor["min"])
        maxs.append(accessor["max"])

print("GLB header: valid, version 2")
print(f"GLB size: {len(data)} bytes")
print(f"Preview size: {preview_path.stat().st_size} bytes")
print(f"Nodes: {len(model.get('nodes', []))}")
print(f"Meshes: {len(meshes)}")
print(f"Triangles: {triangles}")
print(f"Materials: {len(model.get('materials', []))}")
print(f"Textures: {len(model.get('textures', []))}")
if mins and maxs:
    overall_min = [min(values[axis] for values in mins) for axis in range(3)]
    overall_max = [max(values[axis] for values in maxs) for axis in range(3)]
    print(f"Local accessor min: {overall_min}")
    print(f"Local accessor max: {overall_max}")
