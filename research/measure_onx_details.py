import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).parent / "_cad"))

from OCP.Bnd import Bnd_Box
from OCP.BRepAdaptor import BRepAdaptor_Surface
from OCP.BRepBndLib import BRepBndLib
from OCP.GeomAbs import GeomAbs_Cylinder
from OCP.IFSelect import IFSelect_RetDone
from OCP.STEPCAFControl import STEPCAFControl_Reader
from OCP.TCollection import TCollection_ExtendedString
from OCP.TDataStd import TDataStd_Name
from OCP.TDocStd import TDocStd_Document
from OCP.TopAbs import TopAbs_FACE
from OCP.TopExp import TopExp_Explorer
from OCP.TopLoc import TopLoc_Location
from OCP.TopoDS import TopoDS
from OCP.XCAFApp import XCAFApp_Application
from OCP.XCAFDoc import XCAFDoc_DocumentTool
from OCP.collections import Sequence_TDF_Label

STEP_PATH = Path(__file__).parent / "ONX3248G035_3D_File.stp"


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
    return tuple(round(value, 4) for value in (
        box.GetXMin(), box.GetYMin(), box.GetZMin(),
        box.GetXMax(), box.GetYMax(), box.GetZMax(),
    ))


app = XCAFApp_Application.GetApplication_s()
doc = TDocStd_Document(TCollection_ExtendedString("MDTV-CAF"))
app.NewDocument(TCollection_ExtendedString("MDTV-CAF"), doc)
reader = STEPCAFControl_Reader()
if reader.ReadFile(str(STEP_PATH)) != IFSelect_RetDone:
    raise RuntimeError("Cannot read STEP file")
reader.Transfer(doc)
shape_tool = XCAFDoc_DocumentTool.ShapeTool_s(doc.Main())


def inspect_dielectric(name, shape):
    explorer = TopExp_Explorer(shape, TopAbs_FACE)
    index = 0
    while explorer.More():
        index += 1
        face = TopoDS.Face(explorer.Current())
        adaptor = BRepAdaptor_Surface(face)
        if adaptor.GetType() == GeomAbs_Cylinder:
            cylinder = adaptor.Cylinder()
            axis = cylinder.Axis()
            location = axis.Location()
            radius = cylinder.Radius()
            x, y = location.X(), location.Y()
            if abs(abs(x) - 36.0) < 0.5 and abs(abs(y) - 24.25) < 0.5:
                print(
                    name,
                    "face", index,
                    "radius", round(radius, 4),
                    "diameter", round(2 * radius, 4),
                    "axis", tuple(round(v, 4) for v in (x, y, location.Z())),
                    "direction", tuple(round(v, 4) for v in (
                        axis.Direction().X(), axis.Direction().Y(), axis.Direction().Z(),
                    )),
                    "bbox", bbox(face),
                    flush=True,
                )
        explorer.Next()


def walk(label, path, depth=0, parent_location=None):
    if parent_location is None:
        parent_location = TopLoc_Location()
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
    if name.startswith("Dielectric_"):
        inspect_dielectric(name, shape)
    components = Sequence_TDF_Label()
    if shape_tool.GetComponents_s(target, components, False):
        for index in range(1, components.Length() + 1):
            walk(components.Value(index), current_path, depth + 1, child_location)


free_shapes = Sequence_TDF_Label()
shape_tool.GetFreeShapes(free_shapes)
for index in range(1, free_shapes.Length() + 1):
    walk(free_shapes.Value(index), [])
