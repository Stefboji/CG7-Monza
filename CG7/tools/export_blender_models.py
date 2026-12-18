"""
Export the Blender models used by CG7 to OBJ (Assimp 3.0 cannot read modern .blend files).

Run with Blender in background mode, once per file:
  blender -b F1CAR.blend  --python tools/export_blender_models.py -- car  models/f1car.obj
  blender -b F1Tyre.blend --python tools/export_blender_models.py -- tyre models/f1tyre.obj

car : all mesh objects, modifiers (Mirror, Subdivision) applied, one OBJ object per part
      so the program can colour each part by its name.
tyre: the tyre is a plane arrayed with the "Array" geometry-nodes modifier and bent with a
      Simple Deform (Bend). In the file the bend is 45 deg (an arc); it is set to 360 deg to
      close the ring and a Solidify modifier gives the tread its width.
Axes: Blender Z-up -> OBJ Y-up (forward -Z).
"""
import bpy
import math
import sys

argv = sys.argv[sys.argv.index("--") + 1:]
kind, out_path = argv[0], argv[1]

if kind == "tyre":
    o = bpy.data.objects["Plane"]
    bend = next(m for m in o.modifiers if m.type == "SIMPLE_DEFORM")
    bend.angle = math.radians(360.0)
    sol = o.modifiers.new("TreadWidth", "SOLIDIFY")
    sol.thickness = 2.2          # ring outer radius is ~2.0 -> width/diameter ~0.55 like an F1 tyre
    sol.offset = 0.0
    sol.use_even_offset = True

materials = False
if kind == "wheel":
    # SC20 RIMS.blend: complete wheel (tyre, rim, brake disc, caliper, centre lock, logo).
    # Point the image textures at clean file names; tools/prepare_textures.py copies the
    # matching files from the download's textures folder next to the OBJ.
    materials = True
    names = {"Fabric004": "sc20_carbon.jpg", "lamborghini_logo": "sc20_logo.jpg", "WheelsGT": "sc20_tyre_text.png"}
    for img in bpy.data.images:
        for key, fname in names.items():
            if key in img.name or key in img.filepath:
                img.filepath = "//" + fname
                break
        else:
            img.filepath = "//missing_" + "".join(c for c in img.name if c.isalnum()) + ".png"
    # report which materials sit off the axle (brake caliper -> does not spin)
    import mathutils
    dg = bpy.context.evaluated_depsgraph_get()
    acc = {}
    for o in bpy.data.objects:
        if o.type != "MESH":
            continue
        e = o.evaluated_get(dg)
        me = e.to_mesh()
        for poly in me.polygons:
            mat = e.material_slots[poly.material_index].material if e.material_slots else None
            key = mat.name if mat else "-"
            c = o.matrix_world @ poly.center
            s = acc.setdefault(key, [mathutils.Vector(), 0])
            s[0] += c
            s[1] += 1
        e.to_mesh_clear()
    for k, (sumv, cnt) in sorted(acc.items()):
        c = sumv / cnt
        print("MATCENTER", k, cnt, tuple(round(x, 2) for x in c))

for o in bpy.data.objects:
    o.select_set(o.type == "MESH")

bpy.ops.wm.obj_export(
    filepath=out_path,
    export_selected_objects=True,
    apply_modifiers=True,
    export_materials=materials,
    path_mode="STRIP",
    export_normals=True,
    export_uv=materials,
    export_triangulated_mesh=True,
    export_object_groups=False,
    forward_axis="NEGATIVE_Z",
    up_axis="Y",
)
print("EXPORTED", kind, out_path)
