"""Light and inspect the exported Cybertruck GLB in a separate Blender session."""

import math
from pathlib import Path
import sys

import bpy
from mathutils import Vector

if not bpy.app.background:
    raise RuntimeError("Run this script in a new background Blender process")

args = sys.argv[sys.argv.index("--") + 1:]
model, output = (Path(s).resolve() for s in args[:2])
width = int(args[2]) if len(args) > 2 else 1920
samples = int(args[3]) if len(args) > 3 else 48
view = args[4] if len(args) > 4 else "hero"
bpy.ops.wm.read_factory_settings(use_empty=True)
bpy.ops.import_scene.gltf(filepath=str(model))
scene = bpy.context.scene
scene.render.engine = "CYCLES"
scene.render.resolution_x = width
scene.render.resolution_y = round(width * .5625)
scene.render.resolution_percentage = 100
scene.cycles.samples = samples
scene.cycles.use_denoising = True
scene.cycles.max_bounces = 7
scene.cycles.sample_clamp_indirect = 4
scene.render.image_settings.file_format = "PNG"
scene.render.filepath = str(output.with_suffix(".png"))
scene.view_settings.view_transform = "AgX"
scene.view_settings.look = "AgX - Medium High Contrast"
scene.view_settings.exposure = -.47
prefs = bpy.context.preferences.addons["cycles"].preferences
for kind in ("OPTIX", "METAL", "HIP", "CUDA"):
    try:
        devices = prefs.get_devices_for_type(kind)
        if not any(d.type == kind for d in devices):
            continue
        prefs.compute_device_type = kind
        for d in devices:
            d.use = d.type == kind
        scene.cycles.device = "GPU"
        break
    except (TypeError, RuntimeError):
        continue

def shader(mat):
    return next(n for n in mat.node_tree.nodes if n.type == "BSDF_PRINCIPLED")

def aim(ob, target):
    ob.rotation_euler = (Vector(target) - ob.location).to_track_quat("-Z","Y").to_euler()

def set_input(socket, value):
    for link in list(socket.links):
        socket.id_data.links.remove(link)
    socket.default_value = value

# Use a thin pane for the studio. Real-time alpha is replaced with optical
# transmission here, so softboxes and silhouettes reflect at grazing angles.
for mat in list(bpy.data.materials):
    if not mat.node_tree:
        continue
    if mat.name == "Laminated glass":
        tree = mat.node_tree
        sheet = shader(mat)
        set_input(sheet.inputs["Alpha"], 1.)
        set_input(sheet.inputs["Base Color"], (.012,.018,.027,1))
        sheet.inputs["Roughness"].default_value = .048
        sheet.inputs["Metallic"].default_value = .33
        transparent = tree.nodes.new("ShaderNodeBsdfTransparent")
        transparent.inputs[0].default_value = (.78,.88,.94,1)
        mix = tree.nodes.new("ShaderNodeMixShader")
        mix.inputs[0].default_value = .32
        tree.links.new(sheet.outputs[0],mix.inputs[1])
        tree.links.new(transparent.outputs[0],mix.inputs[2])
        target = next(n for n in tree.nodes if n.type == "OUTPUT_MATERIAL")
        tree.links.new(mix.outputs[0],target.inputs[0])
    if mat.name == "Daylight running lights":
        sheet = shader(mat)
        if sheet.inputs["Base Color"].is_linked:
            rgb = sheet.inputs["Base Color"].links[0].from_socket
            mat.node_tree.links.new(rgb,sheet.inputs["Emission Color"])
        sheet.inputs["Emission Strength"].default_value = 5.5

scene.world = bpy.data.worlds.new("Pavilion")
scene.world.color = (.07,.083,.105)

# The backdrop curves behind the vehicle. Add slight orange peel to the
# polished concrete, using object coordinates to keep the grain in metres.
bpy.ops.mesh.primitive_plane_add(size=160,location=(0,0,-.0001))
floor=bpy.context.object
floor.name="Studio floor"
concrete=bpy.data.materials.new("Honed basalt")
if not concrete.node_tree:
    concrete.use_nodes=True
tree=concrete.node_tree
base=shader(concrete)
base.inputs["Base Color"].default_value=(.034,.041,.051,1)
base.inputs["Roughness"].default_value=.316
coord=tree.nodes.new("ShaderNodeTexCoord")
noise=tree.nodes.new("ShaderNodeTexNoise")
noise.inputs["Scale"].default_value=112
noise.inputs["Detail"].default_value=3
bump=tree.nodes.new("ShaderNodeBump")
bump.inputs["Strength"].default_value=.18
bump.inputs["Distance"].default_value=.002
tree.links.new(coord.outputs["Object"],noise.inputs["Vector"])
tree.links.new(noise.outputs["Fac"],bump.inputs["Height"])
tree.links.new(bump.outputs["Normal"],base.inputs["Normal"])
floor.data.materials.append(concrete)
# Curve the foot of the wall into a continuous studio sweep.
profile=[(10,0)]+[(10+4*math.sin(i*math.pi/56),4-4*math.cos(i*math.pi/56)) for i in range(1,29)]+[(14,21)]
n=120
vertices=[(r*math.cos(i*math.tau/n),r*math.sin(i*math.tau/n),z-.00009) for r,z in profile for i in range(n)]
faces=[]
for k in range(len(profile)-1):
    for i in range(n):
        p,q=k*n+i,k*n+(i+1)%n
        faces.append((p,p+n,q+n,q))
mesh=bpy.data.meshes.new("Cyclorama")
mesh.from_pydata(vertices,[],faces)
wall=bpy.data.objects.new("Curved backdrop",mesh)
scene.collection.objects.link(wall)
wall.data.materials.append(concrete)
for poly in wall.data.polygons:
    poly.use_smooth=True

def softbox(name, loc, target, watts, w, h, colour=(1.,1.,1.)):
    data=bpy.data.lights.new(name,"AREA")
    data.energy=watts
    data.shape="RECTANGLE"
    data.size=w
    data.size_y=h
    data.color=colour
    ob=bpy.data.objects.new(name,data)
    scene.collection.objects.link(ob)
    ob.location=loc
    aim(ob,target)
    return ob

softbox("Skylight",(.4,0,6.7),(0,0,0),670,3,8,(.95,.97,1))
softbox("Front strip",(3.1,4.9,3.4),(0,1,1),520,5.8,1.1,(1,.9,.81))
softbox("Driver bank",(-4.8,-.2,5.55),(0,0,.8),605,6.6,1.05,(.8,.9,1))
softbox("Contour strip",(3.4,-4.5,3.2),(0,0,.75),1080,5,1,(.87,.92,1))
softbox("Cove", (4,-4,5),(10,-9,1.5),2200,7,4,(.63,.75,1))
softbox("Wheel rake",(-4.9,4.1,1.74),(-1,1,.34),105,2.6,1.3,(1,.93,.84))
softbox("Steel line",(-5.5,-5.6,1.6),(-1,0,.93),48,6,.43,(.93,.97,1))
views = {"hero":((-8.3,8.6,2.18),(0,.27,.87),63),
         "front":((8.4,8.5,.85),(0,.26,.89),64),
         "side":((-12.6,.5,1.36),(0,0,.87),66),
         "wheel":((-3.38,2.63,.57),(-1,1.78,.45),50),
         "rear":((7.7,-8.5,3.17),(0,-.16,.88),62)}
for title, (loc, target, lens) in views.items():
    data=bpy.data.cameras.new(title)
    data.lens=lens
    cam=bpy.data.objects.new(title,data)
    scene.collection.objects.link(cam)
    cam.location=loc
    aim(cam,target)
    if title==view:
        scene.camera=cam
if len(args)>5 and args[5]=="save":
    bpy.ops.object.select_all(action="DESELECT")
    for screen in bpy.data.screens:
        for area in screen.areas:
            if area.type=="VIEW_3D":
                space=area.spaces.active
                space.region_3d.view_perspective="CAMERA"
                space.overlay.show_overlays=False
                space.shading.type="MATERIAL"
    scene.render.filepath="//"+output.stem+".png"
    bpy.ops.file.pack_all()
    bpy.ops.wm.save_as_mainfile(filepath=str(output.with_suffix(".blend")),compress=True)
bpy.ops.render.render(write_still=True)
