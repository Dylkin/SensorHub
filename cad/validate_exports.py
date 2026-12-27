import json
import struct
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / "research" / "_cad"))
import cadquery as cq


def inspect_step(path):
    imported = cq.importers.importStep(str(path))
    shape = imported.val()
    box = shape.BoundingBox()
    return {
        "valid": shape.isValid(),
        "solids": len(imported.solids().vals()),
        "volume_mm3": round(shape.Volume(), 3),
        "bounds_mm": {
            "x": [round(box.xmin, 4), round(box.xmax, 4)],
            "y": [round(box.ymin, 4), round(box.ymax, 4)],
            "z": [round(box.zmin, 4), round(box.zmax, 4)],
        },
    }


def inspect_stl(path):
    data = path.read_bytes()
    triangles = struct.unpack_from("<I", data, 80)[0]
    expected_size = 84 + triangles * 50
    return {
        "triangles": triangles,
        "binary_length_valid": len(data) == expected_size,
        "size_bytes": len(data),
    }


def inspect_glb(path):
    data = path.read_bytes()
    magic, version, declared_length = struct.unpack_from("<4sII", data, 0)
    json_length, json_type = struct.unpack_from("<I4s", data, 12)
    model = json.loads(data[20:20 + json_length])
    accessors = model.get("accessors", [])
    triangles = 0
    for mesh in model.get("meshes", []):
        for primitive in mesh.get("primitives", []):
            if primitive.get("mode", 4) != 4:
                continue
            if "indices" in primitive:
                triangles += accessors[primitive["indices"]]["count"] // 3
            elif "POSITION" in primitive.get("attributes", {}):
                triangles += accessors[primitive["attributes"]["POSITION"]]["count"] // 3
    return {
        "valid_header": magic == b"glTF" and version == 2 and declared_length == len(data) and json_type == b"JSON",
        "nodes": len(model.get("nodes", [])),
        "meshes": len(model.get("meshes", [])),
        "triangles": triangles,
        "size_bytes": len(data),
    }


report = {
    "base_step": inspect_step(ROOT / "enclosure_base.step"),
    "lid_step": inspect_step(ROOT / "enclosure_lid.step"),
    "base_stl": inspect_stl(ROOT / "enclosure_base.stl"),
    "lid_stl": inspect_stl(ROOT / "enclosure_lid.stl"),
    "assembly_glb": inspect_glb(ROOT / "enclosure_cad_assembly.glb"),
    "exploded_glb": inspect_glb(ROOT / "enclosure_cad_exploded.glb"),
}

assert report["base_step"]["valid"] and report["base_step"]["solids"] == 1
assert report["lid_step"]["valid"] and report["lid_step"]["solids"] == 1
assert report["base_stl"]["binary_length_valid"]
assert report["lid_stl"]["binary_length_valid"]
assert report["assembly_glb"]["valid_header"]
assert report["exploded_glb"]["valid_header"]

(ROOT / "enclosure_export_check.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
print(json.dumps(report, indent=2))
