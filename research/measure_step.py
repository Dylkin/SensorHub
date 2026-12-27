import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent / "_cad"))

from OCP.Bnd import Bnd_Box
from OCP.BRepBndLib import BRepBndLib
from OCP.IFSelect import IFSelect_RetDone
from OCP.STEPCAFControl import STEPCAFControl_Reader
from OCP.TCollection import TCollection_ExtendedString
from OCP.TDataStd import TDataStd_Name
from OCP.TDocStd import TDocStd_Document
from OCP.TopLoc import TopLoc_Location
from OCP.XCAFApp import XCAFApp_Application
from OCP.XCAFDoc import XCAFDoc_DocumentTool
from OCP.collections import Sequence_TDF_Label

STEP_PATH = Path(__file__).parent / "ONX3248G035_3D_File.stp"
TARGETS = (
    "ONX", "CN_", "USB", "SW_", "LED", "MICROSD", "IPX", "PL_2520",
    "Dielectric", "Shapes", "SILKSCREEN", "SOLDERMASK",
)


def label_name(label):
    attribute = TDataStd_Name()
    if label.FindAttribute(TDataStd_Name.GetID_s(), attribute):
        return attribute.Get().ToExtString()
    return "<unnamed>"


def bbox(shape):
    box = Bnd_Box()
    BRepBndLib.Add_s(shape, box, True)
    if box.IsVoid():
        return None
    values = (box.GetXMin(), box.GetYMin(), box.GetZMin(), box.GetXMax(), box.GetYMax(), box.GetZMax())
    return tuple(round(value, 4) for value in values)


app = XCAFApp_Application.GetApplication_s()
doc = TDocStd_Document(TCollection_ExtendedString("MDTV-CAF"))
app.NewDocument(TCollection_ExtendedString("MDTV-CAF"), doc)
reader = STEPCAFControl_Reader()
if reader.ReadFile(str(STEP_PATH)) != IFSelect_RetDone:
    raise RuntimeError("Cannot read STEP file")
reader.Transfer(doc)
shape_tool = XCAFDoc_DocumentTool.ShapeTool_s(doc.Main())

visited = set()


def walk(label, path, depth=0, parent_location=None):
    if parent_location is None:
        parent_location = TopLoc_Location()
    tag = label.Tag()
    name = label_name(label)
    current_path = path + [name]
    referred = type(label)()
    target = label
    if shape_tool.GetReferredShape_s(label, referred):
        target = referred
        name = label_name(referred)
        current_path.append("->" + name)
    local_shape = shape_tool.GetShape_s(label)
    shape = local_shape.Moved(parent_location)
    child_location = parent_location.Multiplied(local_shape.Location())
    if depth < 3 or any(target_name in " ".join(current_path) for target_name in TARGETS):
        components_count = Sequence_TDF_Label()
        shape_tool.GetComponents_s(target, components_count, False)
        print("NODE", depth, " | ".join(current_path), bbox(shape), "TAG", tag, "ASSEMBLY", shape_tool.IsAssembly_s(target), "COMPONENTS", components_count.Length(), flush=True)
    components = Sequence_TDF_Label()
    if shape_tool.GetComponents_s(target, components, False):
        for index in range(1, components.Length() + 1):
            component = components.Value(index)
            key = (tuple(current_path), component.Tag())
            if key not in visited:
                visited.add(key)
                walk(component, current_path, depth + 1, child_location)


free_shapes = Sequence_TDF_Label()
shape_tool.GetFreeShapes(free_shapes)
print("FREE SHAPES", free_shapes.Length())
for index in range(1, free_shapes.Length() + 1):
    walk(free_shapes.Value(index), [])
