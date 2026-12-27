from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / "research" / "_cad"))

import cadquery as cq
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
import numpy as np
from matplotlib.patches import Circle, Rectangle
import vtkmodules.vtkRenderingOpenGL2  # noqa: F401 — registers the OpenGL backend
from vtkmodules.vtkCommonCore import vtkPoints
from vtkmodules.vtkCommonDataModel import vtkCellArray, vtkPolyData, vtkTriangle
from vtkmodules.vtkIOImage import vtkPNGWriter
from vtkmodules.vtkRenderingCore import (
    vtkActor,
    vtkPolyDataMapper,
    vtkRenderer,
    vtkRenderWindow,
    vtkWindowToImageFilter,
)

PARAMS = json.loads((ROOT / "enclosure_parameters.json").read_text(encoding="utf-8"))
E = PARAMS["enclosure"]
D = PARAMS["display"]
M = PARAMS["modem"]
S = PARAMS["solar"]
F = PARAMS["service_features"]

W = E["width"]
H = E["height"]
BASE_H = E["base_height"]
WALL = E["wall"]
FLOOR = E["floor"]
LID_T = E["lid_thickness"]
FRONT_Z = BASE_H + LID_T


def box_at(width, depth, height, x, y, z):
    return cq.Workplane("XY").box(
        width, depth, height, centered=(False, False, False)
    ).translate((x, y, z))


def rounded_block(width, depth, height, radius, x, y, z):
    result = box_at(width, depth, height, x, y, z)
    if radius > 0:
        result = result.edges("|Z").fillet(radius)
    return result


def cylinders_z(points, radius, z, height):
    return (
        cq.Workplane("XY", origin=(0, 0, z))
        .pushPoints(points)
        .circle(radius)
        .extrude(height)
    )


def pcb(width, depth, thickness, origin, hole_points, hole_diameter):
    x, y, z = origin
    board = box_at(width, depth, thickness, x, y, z)
    holes = [(x + hx, y + hy) for hx, hy in hole_points]
    return board.cut(cylinders_z(holes, hole_diameter / 2, z - 0.5, thickness + 1.0))


def color(rgb):
    return cq.Color(*rgb)


parts = []


def add_part(name, shape, rgb, group):
    parts.append({"name": name, "shape": shape, "rgb": rgb, "group": group})
    return shape


# ---------- Base shell and mounting posts ----------
outer = rounded_block(W, H, BASE_H, E["outer_radius"], 0, 0, 0)
inner = rounded_block(
    W - 2 * WALL,
    H - 2 * WALL,
    BASE_H,
    max(E["outer_radius"] - WALL, 1.0),
    WALL,
    WALL,
    FLOOR,
)
base = outer.cut(inner)

c = E["corner_post_offset"]
corner_points = [(c, c), (W - c, c), (c, H - c), (W - c, H - c)]
corner_posts = cylinders_z(
    corner_points,
    E["corner_post_diameter"] / 2,
    FLOOR,
    BASE_H - FLOOR,
)
base = base.union(corner_posts)

for module in (M, S):
    ox, oy, oz = module["origin_xyz"]
    points = [(ox + hx, oy + hy) for hx, hy in (
        module["hole_centers_xy"] if module is M else module["hole_centers_xy_calculated"]
    )]
    standoffs = cylinders_z(
        points,
        module["standoff_diameter"] / 2,
        FLOOR,
        oz - FLOOR,
    )
    base = base.union(standoffs)
    pilot = cylinders_z(
        points,
        module["standoff_pilot_diameter"] / 2,
        oz - 5.0,
        5.5,
    )
    base = base.cut(pilot)

corner_pilots = cylinders_z(
    corner_points,
    E["corner_pilot_diameter"] / 2,
    BASE_H - 12.0,
    12.5,
)
base = base.cut(corner_pilots)

# Bottom service windows.
for feature in F["bottom_windows"]:
    cutout = box_at(
        feature["width"],
        WALL + 2.0,
        feature["height"],
        feature["x_center"] - feature["width"] / 2,
        -1.0,
        feature["z_center"] - feature["height"] / 2,
    )
    base = base.cut(cutout)

# Shared top service window for Solar IN / USB / output cables.
top_feature = F["solar_top_service_window"]
top_cutout = box_at(
    top_feature["width"],
    WALL + 2.0,
    top_feature["height"],
    top_feature["x_center"] - top_feature["width"] / 2,
    H - WALL - 1.0,
    top_feature["z_center"] - top_feature["height"] / 2,
)
base = base.cut(top_cutout)

# Optional antenna bulkhead holes on the right wall.
antenna = F["antenna_holes"]
for y in antenna["y_positions"]:
    hole = (
        cq.Workplane("YZ", origin=(W - WALL - 1.0, 0, 0))
        .pushPoints([(y, antenna["z_center"])])
        .circle(antenna["diameter"] / 2)
        .extrude(WALL + 2.0)
    )
    base = base.cut(hole)

add_part("BASE_PRINT", base, (0.72, 0.76, 0.82), "base")

# ---------- Lid, display recess and display mounting posts ----------
lid = rounded_block(W, H, LID_T, E["outer_radius"], 0, 0, BASE_H)

lens_x, lens_y = D["lens_origin_xy"]
lens_w = D["lens_width"]
lens_h = D["lens_height"]
recess_clearance = D["lens_recess_clearance"]
recess = rounded_block(
    lens_w + recess_clearance,
    lens_h + recess_clearance,
    D["lens_recess_depth"] + 0.2,
    D["lens_radius"] + recess_clearance / 2,
    lens_x - recess_clearance / 2,
    lens_y - recess_clearance / 2,
    FRONT_Z - D["lens_recess_depth"],
)
lid = lid.cut(recess)

window_w = D["window_width"] + D["window_clearance"]
window_h = D["window_height"] + D["window_clearance"]
window_x = lens_x + (lens_w - window_w) / 2
window_y = lens_y + (lens_h - window_h) / 2
window = box_at(window_w, window_h, LID_T + 2.0, window_x, window_y, BASE_H - 1.0)
lid = lid.cut(window)

# The published 82.95 mm dimension places the PCB 9.49 mm below the lens top.
pcb_x = lens_x + D["pcb_side_offset_from_lens"]
pcb_y = lens_y + lens_h - D["pcb_top_offset_from_lens"] - D["pcb_height_portrait"]
component_surface_z = FRONT_Z - D["front_to_component_surface"]
pcb_front_z = component_surface_z + D["pcb_thickness"]

display_mount_local = [(3.0, 3.0), (51.5, 3.0), (3.0, 75.0), (51.5, 75.0)]
display_mount_points = [(pcb_x + x, pcb_y + y) for x, y in display_mount_local]
display_posts = cylinders_z(
    display_mount_points,
    D["mount_post_diameter"] / 2,
    pcb_front_z,
    BASE_H - pcb_front_z,
)
lid = lid.union(display_posts)
display_pilots = cylinders_z(
    display_mount_points,
    D["mount_pilot_diameter"] / 2,
    pcb_front_z - 0.2,
    FRONT_Z - pcb_front_z + 0.7,
)
lid = lid.cut(display_pilots)

# Enclosure screws and counterbores.
lid_clearance = cylinders_z(
    corner_points,
    E["lid_screw_clearance"] / 2,
    BASE_H - 1.0,
    LID_T + 2.0,
)
lid = lid.cut(lid_clearance)
counterbores = cylinders_z(
    corner_points,
    E["lid_counterbore_diameter"] / 2,
    FRONT_Z - E["lid_counterbore_depth"],
    E["lid_counterbore_depth"] + 0.5,
)
lid = lid.cut(counterbores)

# Estimated Solar access features, intentionally isolated in the parameter file.
access = F["solar_lid_access_estimated"]
lid = lid.cut(cylinders_z(
    [tuple(access["boot_hole_xy"])],
    access["boot_hole_diameter"] / 2,
    BASE_H - 1.0,
    LID_T + 2.0,
))
slot_w, slot_h = access["battery_switch_slot_xy"]
slot_x, slot_y = access["battery_switch_center_xy"]
lid = lid.cut(box_at(slot_w, slot_h, LID_T + 2.0, slot_x - slot_w / 2, slot_y - slot_h / 2, BASE_H - 1.0))
lid = lid.cut(cylinders_z(
    [tuple(point) for point in access["battery_led_centers_xy"]],
    access["battery_led_hole_diameter"] / 2,
    BASE_H - 1.0,
    LID_T + 2.0,
))

add_part("LID_PRINT", lid, (0.82, 0.85, 0.89), "lid")

# ---------- Nextion display assembly, mounted to the lid ----------
lens = rounded_block(
    lens_w,
    lens_h,
    D["lens_thickness"],
    D["lens_radius"],
    lens_x,
    lens_y,
    FRONT_Z - D["lens_thickness"],
)
add_part("NEXTION_LENS_61x92_44", lens, (0.035, 0.09, 0.14), "display")

lcd_body = box_at(
    lens_w - 1.0,
    lens_h - 1.0,
    BASE_H - pcb_front_z,
    lens_x + 0.5,
    lens_y + 0.5,
    pcb_front_z,
)
add_part("NEXTION_LCD_BODY", lcd_body, (0.15, 0.16, 0.18), "display")

nextion_pcb = pcb(
    D["pcb_width_portrait"],
    D["pcb_height_portrait"],
    D["pcb_thickness"],
    (pcb_x, pcb_y, component_surface_z),
    display_mount_local,
    D["mount_hole_diameter"],
)
add_part("NEXTION_PCB_V1_2", nextion_pcb, (0.035, 0.04, 0.045), "display")

# Exact nominal body bounds extracted from the official V1.2 STEP model.
# Source coordinates are landscape, USB-C on the right. Map to portrait, USB-C at bottom.
nextion_components = [
    ("USB_C", 70.650, 22.780, 78.000, 31.720, 3.160, (0.65, 0.68, 0.70)),
    ("RTC_BAT", 72.835, 36.800, 77.035, 44.100, 4.750, (0.85, 0.83, 0.70)),
    ("BAT", 72.840, 12.150, 77.040, 19.450, 4.750, (0.85, 0.83, 0.70)),
    ("SPK", 26.350, 0.700, 33.650, 4.900, 4.750, (0.85, 0.83, 0.70)),
    ("UART1_GROVE", 28.550, 48.600, 40.550, 53.700, 8.300, (0.85, 0.83, 0.70)),
    ("I2C_GROVE", 43.900, 48.605, 55.900, 53.705, 8.300, (0.85, 0.83, 0.70)),
    ("UART0", 36.500, 0.300, 51.500, 8.550, 7.800, (0.85, 0.83, 0.70)),
    ("MIC_FPC", 0.300, 41.100, 5.700, 47.500, 2.000, (0.85, 0.85, 0.80)),
    ("GPIO_FPC", 0.400, 19.450, 5.300, 35.050, 3.100, (0.85, 0.85, 0.80)),
    ("CAMERA_FPC", 24.550, 19.450, 29.450, 35.050, 3.100, (0.85, 0.85, 0.80)),
    ("LCD_FPC", 49.100, 18.000, 54.000, 36.600, 3.100, (0.85, 0.85, 0.80)),
    ("MICROSD", 7.625, 0.500, 22.375, 15.000, 2.000, (0.60, 0.62, 0.65)),
    ("IPEX", 24.400, 44.195, 27.000, 46.795, 1.250, (0.75, 0.65, 0.30)),
    ("RESET", 57.850, 50.750, 62.450, 54.250, 1.900, (0.20, 0.20, 0.22)),
    ("BOOT", 65.850, 50.750, 70.450, 54.250, 1.900, (0.20, 0.20, 0.22)),
    ("POWER_SWITCH", 59.650, -0.050, 66.350, 4.175, 1.400, (0.20, 0.20, 0.22)),
    ("PWR_LED", 70.350, 2.600, 71.150, 4.200, 0.600, (0.90, 0.05, 0.03)),
    ("CHG_LED", 74.300, 8.650, 75.900, 9.450, 0.600, (0.90, 0.05, 0.03)),
]
for name, xmin, ymin, xmax, ymax, height, rgb in nextion_components:
    # Rotation: portrait_x = landscape_y; portrait_y = 78 - landscape_x.
    x = pcb_x + ymin
    y = pcb_y + D["pcb_height_portrait"] - xmax
    width = ymax - ymin
    depth = xmax - xmin
    shape = box_at(width, depth, height, x, y, component_surface_z - height)
    add_part("NEXTION_" + name, shape, rgb, "display")

# ---------- A7670E and Solar PCBs with simple component envelopes ----------
mx, my, mz = M["origin_xyz"]
modem_board = pcb(
    M["width"], M["height"], M["pcb_thickness_assumed"], M["origin_xyz"],
    M["hole_centers_xy"], M["hole_diameter_assumed"],
)
add_part("A7670E_PCB_REV_UNPUBLISHED", modem_board, (0.03, 0.22, 0.48), "boards")
modem_top = mz + M["pcb_thickness_assumed"]
add_part("A7670E_RF_SHIELD", box_at(30, 22, 2.6, mx + 12, my + 4, modem_top), (0.62, 0.65, 0.68), "boards")
add_part("A7670E_USB_ESTIMATED", box_at(9, 6, 3.2, mx + 51, my - 0.5, modem_top), (0.65, 0.68, 0.70), "boards")
add_part("A7670E_AUDIO_ESTIMATED", box_at(10, 8, 5.0, mx + 34, my - 0.5, modem_top), (0.10, 0.10, 0.12), "boards")
add_part("A7670E_CONTROL_HEADER", box_at(4, 22, 2.5, mx + 59, my + 4, modem_top), (0.08, 0.08, 0.09), "boards")

sx, sy, sz = S["origin_xyz"]
solar_board = pcb(
    S["width"], S["height"], S["pcb_thickness_assumed"], S["origin_xyz"],
    S["hole_centers_xy_calculated"], S["hole_diameter"],
)
add_part("SOLAR_PCB_REV2_0", solar_board, (0.03, 0.28, 0.50), "boards")
solar_top = sz + S["pcb_thickness_assumed"]
add_part("SOLAR_14500_HOLDER", box_at(58, 19, 12, sx + 3, sy + 8, solar_top), (0.08, 0.08, 0.09), "boards")
battery_center_z = sz + S["overall_height"] - 7.0
battery = (
    cq.Workplane("YZ", origin=(sx + 7, sy + 17.5, battery_center_z))
    .circle(7.0)
    .extrude(50.0)
)
add_part("14500_BATTERY_ENVELOPE", battery, (0.65, 0.67, 0.70), "boards")
# Visual envelopes only; exact connector positions remain subject to measurement.
add_part("SOLAR_DC002_ENVELOPE", box_at(10, 10, 10, sx + 5, sy + 45, solar_top), (0.08, 0.08, 0.09), "boards")
add_part("SOLAR_TERMINAL_ENVELOPE", box_at(12, 8, 8, sx + 17, sy + 47, solar_top), (0.10, 0.65, 0.20), "boards")
add_part("SOLAR_MICROUSB_ENVELOPE", box_at(8, 6, 3, sx + 29, sy + 50, solar_top), (0.65, 0.68, 0.70), "boards")
add_part("SOLAR_USB_A_ENVELOPE", box_at(14, 10, 7, sx + 41, sy + 45, solar_top), (0.65, 0.68, 0.70), "boards")
add_part("SOLAR_BOOT_ENVELOPE", box_at(6, 4, 3, sx + 52, sy + 50, solar_top), (0.10, 0.10, 0.12), "boards")
add_part("SOLAR_SWITCH_ENVELOPE", box_at(12, 5, 3, sx + 39, sy - 0.5, solar_top), (0.10, 0.10, 0.12), "boards")

# ---------- Validation of the layout ----------
assert pcb_x + D["pcb_width_portrait"] < mx, "Display and right-side boards overlap in X"
assert my + M["height"] < sy, "Modem and Solar boards overlap in Y"
assert sz + S["overall_height"] < BASE_H, "Solar module collides with the lid"
assert component_surface_z - 8.3 > 0, "Display rear components cross the base floor"
assert len(base.solids().vals()) == 1, "Base must be one printable solid"
assert len(lid.solids().vals()) == 1, "Lid must be one printable solid"
assert base.val().isValid(), "Base geometry is invalid"
assert lid.val().isValid(), "Lid geometry is invalid"


def exploded_shape(part):
    shape = part["shape"]
    if part["group"] == "lid":
        return shape.translate((0, 0, PARAMS["exploded_lid_offset_z"]))
    if part["group"] == "display":
        return shape.translate((0, 0, PARAMS["exploded_display_offset_z"]))
    return shape


def export_assembly(file_path, exploded=False):
    assembly = cq.Assembly(name=file_path.stem)
    for part in parts:
        shape = exploded_shape(part) if exploded else part["shape"]
        assembly.add(shape, name=part["name"], color=color(part["rgb"]))
    assembly.save(str(file_path))


# Individual printable parts.
cq.exporters.export(base, str(ROOT / "enclosure_base.step"))
cq.exporters.export(lid, str(ROOT / "enclosure_lid.step"))
cq.exporters.export(base, str(ROOT / "enclosure_base.stl"), tolerance=0.05, angularTolerance=0.1)
cq.exporters.export(lid, str(ROOT / "enclosure_lid.stl"), tolerance=0.05, angularTolerance=0.1)

# Full parametric assembly and an exploded visualization.
export_assembly(ROOT / "enclosure_cad_assembly.step")
export_assembly(ROOT / "enclosure_cad_assembly.glb")
export_assembly(ROOT / "enclosure_cad_exploded.glb", exploded=True)


def render_exploded():
    renderer = vtkRenderer()
    renderer.SetBackground(1.0, 1.0, 1.0)
    for part in parts:
        vertices, triangles = exploded_shape(part).val().tessellate(0.25)
        if not vertices or not triangles:
            continue
        points = vtkPoints()
        for vertex in vertices:
            points.InsertNextPoint(vertex.x, vertex.y, vertex.z)
        cells = vtkCellArray()
        for triangle_indices in triangles:
            triangle = vtkTriangle()
            for index, vertex_index in enumerate(triangle_indices):
                triangle.GetPointIds().SetId(index, vertex_index)
            cells.InsertNextCell(triangle)
        polydata = vtkPolyData()
        polydata.SetPoints(points)
        polydata.SetPolys(cells)
        mapper = vtkPolyDataMapper()
        mapper.SetInputData(polydata)
        actor = vtkActor()
        actor.SetMapper(mapper)
        actor.GetProperty().SetColor(*part["rgb"])
        actor.GetProperty().SetInterpolationToPhong()
        renderer.AddActor(actor)

    render_window = vtkRenderWindow()
    render_window.SetOffScreenRendering(1)
    render_window.SetSize(1600, 1200)
    render_window.SetMultiSamples(8)
    render_window.AddRenderer(renderer)
    renderer.ResetCamera()
    camera = renderer.GetActiveCamera()
    camera.SetPosition(255, -235, 235)
    camera.SetFocalPoint(85, 60, 52)
    camera.SetViewUp(0, 0, 1)
    renderer.ResetCameraClippingRange()
    render_window.Render()

    capture = vtkWindowToImageFilter()
    capture.SetInput(render_window)
    capture.SetScale(1)
    capture.SetInputBufferTypeToRGB()
    capture.ReadFrontBufferOff()
    capture.Update()
    writer = vtkPNGWriter()
    writer.SetFileName(str(ROOT / "enclosure_cad_exploded.png"))
    writer.SetInputConnection(capture.GetOutputPort())
    writer.Write()
    render_window.Finalize()


def render_plan():
    fig, ax = plt.subplots(figsize=(13, 9), dpi=160)
    ax.add_patch(Rectangle((0, 0), W, H, fill=False, linewidth=2.0, edgecolor="#374151"))
    ax.add_patch(Rectangle((WALL, WALL), W - 2 * WALL, H - 2 * WALL, fill=False, linewidth=0.8, edgecolor="#9ca3af"))
    ax.add_patch(Rectangle((lens_x, lens_y), lens_w, lens_h, facecolor="#dbeafe", edgecolor="#1d4ed8", linewidth=1.5))
    ax.add_patch(Rectangle((window_x, window_y), window_w, window_h, facecolor="#1e3a8a", edgecolor="#1e3a8a", alpha=0.85))
    ax.add_patch(Rectangle((pcb_x, pcb_y), D["pcb_width_portrait"], D["pcb_height_portrait"], fill=False, edgecolor="#111827", linewidth=1.0))
    ax.text(lens_x + lens_w / 2, lens_y + lens_h + 2.0, "ONX3248G035 V1.2", ha="center", fontsize=10)
    ax.add_patch(Rectangle((mx, my), M["width"], M["height"], facecolor="#bfdbfe", edgecolor="#1d4ed8", linewidth=1.4))
    ax.text(mx + M["width"] / 2, my + M["height"] / 2, "A7670E\n65 × 30.5", ha="center", va="center", fontsize=10)
    ax.add_patch(Rectangle((sx, sy), S["width"], S["height"], facecolor="#bfdbfe", edgecolor="#1d4ed8", linewidth=1.4))
    ax.text(sx + S["width"] / 2, sy + S["height"] / 2, "Solar Rev2.0\n65.15 × 56.21", ha="center", va="center", fontsize=10)
    for x, y in display_mount_points:
        ax.add_patch(Circle((x, y), D["mount_hole_diameter"] / 2, facecolor="white", edgecolor="#dc2626", linewidth=1.0))
    for module, points in ((M, M["hole_centers_xy"]), (S, S["hole_centers_xy_calculated"])):
        ox, oy, _ = module["origin_xyz"]
        for hx, hy in points:
            ax.add_patch(Circle((ox + hx, oy + hy), 1.5, facecolor="white", edgecolor="#dc2626", linewidth=1.0))
    for x, y in corner_points:
        ax.add_patch(Circle((x, y), E["corner_post_diameter"] / 2, fill=False, edgecolor="#6b7280", linewidth=1.0))
    ax.annotate("170 mm", (W / 2, -5), ha="center", va="top", fontsize=11)
    ax.annotate("120 mm", (-6, H / 2), ha="right", va="center", rotation=90, fontsize=11)
    ax.set_aspect("equal")
    ax.set_xlim(-15, W + 10)
    ax.set_ylim(-12, H + 10)
    ax.set_xlabel("X, mm")
    ax.set_ylabel("Y, mm")
    ax.set_title("Enclosure plan — board and mounting-hole coordinates")
    ax.grid(True, linewidth=0.25, alpha=0.35)
    fig.tight_layout()
    fig.savefig(ROOT / "enclosure_cad_plan.png", facecolor="white")
    plt.close(fig)


render_exploded()
render_plan()

report = {
    "units": "mm",
    "outer_dimensions": [W, H, FRONT_Z],
    "display_pcb_origin_xyz": [pcb_x, pcb_y, component_surface_z],
    "display_mount_centers": display_mount_points,
    "modem_origin_xyz": M["origin_xyz"],
    "solar_origin_xyz": S["origin_xyz"],
    "solar_top_z": sz + S["overall_height"],
    "lid_underside_z": BASE_H,
    "display_rear_lowest_z": component_surface_z - 8.3,
    "base_valid": base.val().isValid(),
    "lid_valid": lid.val().isValid(),
    "base_solids": len(base.solids().vals()),
    "lid_solids": len(lid.solids().vals()),
    "base_volume_mm3": round(base.val().Volume(), 3),
    "lid_volume_mm3": round(lid.val().Volume(), 3),
    "files": {},
}
for path in sorted(ROOT.glob("enclosure_*")):
    if path.is_file() and path.suffix.lower() in {".step", ".stl", ".glb", ".png"}:
        report["files"][path.name] = path.stat().st_size
(ROOT / "enclosure_validation.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
print(json.dumps(report, indent=2))
