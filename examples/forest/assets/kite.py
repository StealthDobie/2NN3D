"""KITE 07. Run with Blender 5.2 in background. Dimensions in metres."""
import bpy, bmesh, sys, math
from mathutils import Vector as V
from math import sin,cos,pi
from pathlib import Path
root=Path(__file__).resolve().parent
bpy.ops.wm.read_factory_settings(use_empty=True)
S=bpy.context.scene
S.render.engine='CYCLES'
S.cycles.samples=8
S.cycles.use_denoising=True
S.render.resolution_percentage=100
S.view_settings.look='AgX - Medium High Contrast'
def material(name,color,metal=.6,rough=.38,light=0):
    m=bpy.data.materials.new(name)

    p=m.node_tree.nodes.get('Principled BSDF')
    m.diffuse_color=(*color,1)
    for key,value in [('Base Color',m.diffuse_color),('Metallic',metal),('Roughness',rough),
                      ('Emission Color',m.diffuse_color),('Emission Strength',light)]:
        p.inputs[key].default_value=value
    return m
olive=material('Field enamel',(.161,.141,.075),.46)
trim=material('Oxide',(.098,.083,.054))
rubber=material('Elastomer',(.012,.011,.011),.12,.5)
steel=material('Titanium',(.31,.275,.24),.87,.29)
iron=material('Graphite',(.062,.052,.045),.76)
gold=material('Brass',(.49,.25,.068),.81)
ink=material('Ivory',(.79,.685,.47),.17)
lamp=material('Headlight',(1,.53,.18),.1,.24,4)
amber=material('Amber',(1,.16,.005),.1,.2,3)
red=material('Signal',(1,.012,.002),.1,.24,3)
blue=material('Scanner',(.004,.58,1),.2,.18,3)
lite='lite' in sys.argv
group='Hull'
def shape(v,f,m,b=0,name=None):
    mesh=bpy.data.meshes.new(group)
    mesh.from_pydata(v,[],f)
    bm=bmesh.new()
    bm.from_mesh(mesh)
    bmesh.ops.recalc_face_normals(bm,faces=list(bm.faces))
    bm.to_mesh(mesh)
    bm.free()
    o=bpy.data.objects.new(name or group+' / '+m.name,mesh)
    S.collection.objects.link(o)
    mesh.materials.append(m)
    if b and (not lite or b>=.002):
        bevel=o.modifiers.new('Machined edges','BEVEL')
        bevel.width=b
        bevel.segments=1 if lite else 2
        bevel.harden_normals=True
        if m in (olive,trim):
            mesh.materials.append(steel)
            bevel.material=1
    return o
def loft(rows,m,b=0):
    n=len(rows[0])
    v=sum(rows,[])
    faces=[list(range(n)),list(range(len(v)-n,len(v)))]
    for j in range(0,len(v)-n,n):
        for i in range(n):
            a=j+i
            c=j+(i+1)%n
            faces.append((a,c,c+n,a+n))
    return shape(v,faces,m,b)
def hull(rows,m,b=.003):
    return loft([[(x,y,z) for x,z in [(-w+t,l),(w-t,l),(w,l+t),(w,h-t),
                 (w-t,h),(-w+t,h),(-w,h-t),(-w,l+t)]] for y,w,l,h,t in rows],m,b)
def plate(x,d,outline,m,b=.002):
    return loft([[(u,y,z) for y,z in outline] for u in (x-d/2,x+d/2)],m,b)
def box(p,size,m,b=.002):
    x,y,z=p
    a,c,d=V(size)/2
    return plate(x,a*2,[(y-c,z-d),(y+c,z-d),(y+c,z+d),(y-c,z+d)],m,b)
def pipe(points,r,m,n=10,b=0):
    if lite: n=max(5,n//2)
    pts=list(map(V,points))
    rows=[]
    u=(pts[1]-pts[0]).orthogonal().normalized()
    for i,p in enumerate(pts):
        axis=(pts[min(i+1,len(pts)-1)]-pts[max(i-1,0)]).normalized()
        v=axis.cross(u).normalized()
        u=v.cross(axis)
        rows.append([p+r*(u*cos(k*2*pi/n)+v*sin(k*2*pi/n)) for k in range(n)])
    o=loft(rows,m,b)
    for f in list(o.data.polygons)[2:]:
        f.use_smooth=True
    return o
def pin(p,axis,r,d,m,n=20,b=.0009):
    v=V(axis).normalized()*d/2
    return pipe([V(p)-v,V(p)+v],r,m,n,b)
X,Y,Z=V((1,0,0)),V((0,1,0)),V((0,0,1))
def arc(points,r,m):
    pts=list(map(V,points))
    path=[pts[0]]
    for a,c,d in zip(pts,pts[1:],pts[2:]):
        for t in (0,.25,.5,.75,1):
            path.append(c+.35*((a-c)*(1-t)**2+(d-c)*t*t))
    pipe(path+[pts[-1]],r,m)
def screw(p,axis):
    pin(p,axis,.007,.004,steel,10,.0005)
    pin(V(p)+V(axis)*.002,axis,.003,.002,rubber,6,0)
hull([(-.364,.165,.735,.927,.035),(-.212,.277,.735,.992,.055),
      (.15,.282,.774,1.02,.052),(.37,.246,.79,.976,.044)],iron)
hull([(-.378,.174,.748,.926,.029),(-.35,.19,.74,.936,.035)],trim)
hull([(-.382,.156,.763,.913,.024),(-.376,.16,.76,.915,.026)],rubber)
hull([(-.433,.183,.91,.943,.012),(-.25,.278,.955,1.012,.023),
      (-.14,.29,.962,1.026,.026)],olive)
hull([(-.137,.29,.961,1.026,.026),(.139,.289,.965,1.041,.032),
      (.354,.265,.92,1,.034)],olive)
hull([(.137,.284,.779,.968,.034),(.31,.276,.78,.955,.04),
      (.387,.24,.793,.981,.039)],olive)
box((0,.02,.748),(.36,.45,.105),iron,.022)
pin((0,.065,.689),X,.059,.382,iron,32)
for s in [-1,1]:
    plate(s*.274,.032,[(-.243,.947),(-.20,.89),(-.251,.835),(-.15,.851),
          (.131,.855),(.131,.967),(-.15,.973)],olive)
    plate(s*.273,.034,[(-.264,.83),(-.148,.847),(.131,.851),(.131,.812),
          (.05,.807),(.004,.77),(-.16,.764),(-.227,.739),(-.294,.75)],olive)
    plate(s*.282,.024,[(.139,.804),(.341,.824),(.342,.927),(.309,.96),(.139,.967)],olive)
    for y,z in [(-.19,.947),(-.16,.81),(.117,.866),(.117,.947),(.155,.936),(.317,.914),(.32,.836)]:
        screw((s*.294,y,z),s*X)
    for y in [.148,.202]:
        plate(s*.295,.001,[(y,.814),(y+.035,.817),(y+.096,.894),(y+.061,.894)],ink,0)
    pin((s*.293,.224,.957),Y,.011,.078,iron)
    for y in (.179,.269):
        box((s*.295,y,.957),(.022,.017,.038),trim)
    for j in range(2):
        y=.31-j*.052
        x=s*(.234-j*.03)
        arc([(x,y,.808),(x,y,.694),(x,.16,.669+j*.022),(x,.09,.773),(x,-.035,.773)],.009,rubber)
        pin((x,y,.773),Z,.014,.036,gold)
    arc([(s*.181,.122,1.01),(s*.181,.142,1.068),(s*.181,.286,1.068),
         (s*.181,.31,.977)],.009,steel)
    for y in (.122,.31):
        pin((s*.181,y,1.021 if y<.2 else 1.004),Z,.018,.02,iron)
    # Local lettering faces outward on either flank.
    font=bpy.data.curves.new('Callsign','FONT')
    font.body='KITE 07'
    font.align_x=font.align_y='CENTER'
    font.size=.073
    font.extrude=.0003
    font.materials.append(ink)
    o=bpy.data.objects.new('Callsign',font)
    S.collection.objects.link(o)
    o.location=(s*.291,-.028,.91)
    o.rotation_euler=(pi/2,0,s*pi/2)
    o.scale.x=.88

    # Faceted cheek connecting the visor to the cheek rails.
    def cheek(y,x,z,h):
        return [(s*u,y,v) for u,v in [(x-.025,z),(x,z),(x+.014,h),(x-.025,h)]]
    loft([cheek(-.38,.165,.748,.907),cheek(-.297,.243,.74,.942),
          cheek(-.219,.273,.767,.954)],olive,.004)
    for y,z in [(-.307,.811),(-.29,.913)]:
        screw((s*.255,y,z),s*X)
    for j in range(3):
        pin((.18*s,.065,.69),X,.078-j*.004,.081+j*.004,steel if j!=1 else iron,28)
    for j in range(8):
        screw((s*.226,.065+.065*cos(j*pi/4),.69+.065*sin(j*pi/4)),s*X)
    for j in range(6):
        pin((s*.234,.31,.739+j*.005),Z,.010,.002,iron,10,0)
group='Optics'
for x,z,r,m in [(-.063,.836,.073,lamp),(.079,.85,.042,amber)]:
    for i,(k,mat) in enumerate([(1,iron),(.91,steel),(.85,rubber),(.78,gold),(.72,m)]):
        pin((x,-.384-i*.005,z),Y,r*k,.014,mat,36)
    for rad,mat in [(.83,steel),(.75,gold)]:
        pipe([(x+r*rad*cos(t*pi/24),-.411,z+r*rad*sin(t*pi/24)) for t in range(49)],.003,mat,7)
    if m==lamp:
        for j in range(-7,8):
            h=(.051**2-(j*.0066)**2)**.5
            pin((x+j*.0066,-.411,z),Z,.0009,h*2,gold,6,0)
    else:
        pin((x,-.413,z),Y,.013,.005,lamp)
for x in (.057,.078,.099):
    pin((x,-.386,.792),Y,.01,.009,iron)
    pin((x,-.392,.792),Y,.006,.004,red)
for s,y,z in [(-1,-.366,.758),(1,.376,.82)]:
    arc([(-.125,y,z),(-.115,y+s*.067,z-.016),(.115,y+s*.067,z-.016),(.125,y,z)],.011,steel)
    for x in (-.125,.125):
        pin((x,y+s*.01,z),Y,.018,.032,iron)
box((0,.387,.895),(.23,.028,.151),trim,.009)
box((0,.403,.892),(.21,.014,.125),rubber,.005)
for j in range(6):
    box((0,.414,.841+.02*j),(.2,.018,.006),iron,.001)
for x in (-.17,.17):
    box((x,.387,.891),(.072,.045,.094),iron,.012)
    box((x,.407,.891),(.05,.026,.069),red,.01)
    for dz in (-.023,.023):
        arc([(x-.033,.393,.891+dz),(x-.029,.427,.891+dz),
             (x+.029,.427,.891+dz),(x+.033,.393,.891+dz)],.003,steel)
box((0,-.152,1.026),(.192,.112,.016),trim)
for j in range(6):
    box((0,-.19+j*.015,1.035),(.156,.009,.005),iron,.001)
for s in (-1,1):
    # Additional raised shoulder covers and roof catches
    plate(.232*s,.072,[(-.105,1.015),(.07,1.017),(.078,1.04),(-.094,1.032)],olive)
    for y in [-.077,.057]:
        screw((.232*s,y,1.036 if y>0 else 1.032),Z)
    for y in [-.254,-.19]:
        screw((.143*s,y,1.013 if y<-.2 else 1.022),Z)
    for j in range(2):
        pin((s*.218,.065,.692),X,.042,.008+j*.008,steel if j==0 else trim,24)
group='Survey pod'
for z,r,h,m in [(1.042,.103,.02,trim),(1.063,.086,.027,iron),(1.082,.071,.014,steel),
                (1.101,.047,.036,iron)]:
    pin((0,.04,z),Z,r,h,m,32)
for j in range(12):
    a=j*pi/6
    screw((.094*cos(a),.04+.094*sin(a),1.052),Z)
pin((0,.04,1.12),X,.034,.125,iron)
for s in [-1,1]:
    box((s*.043,.04,1.138),(.016,.046,.085),trim,.006)
    pin((s*.065,.04,1.12),X,.023,.01,gold)
    pin((s*.071,.04,1.12),X,.016,.005,steel)
    screw((s*.074,.04,1.12),s*X)
hull([(-.124,.052,1.156,1.251,.018),(.085,.057,1.148,1.252,.021),
      (.17,.042,1.165,1.23,.013)],olive)
for i,m in enumerate([iron,steel,rubber,blue]):
    pin((0,-.13-i*.009,1.203),Y,[.043,.039,.034,.026][i],.021,m,32)
for s in [-1,1]:
    box((s*.055,-.02,1.219),(.005,.105,.011),rubber)
    arc([(s*.02,.16,1.2),(s*.02,.243,1.2),(s*.02,.242,1.123),(s*.02,.07,1.106)],.009,rubber)
for z,r,d,m in [(1.015,.021,.066,iron),(1.061,.014,.036,steel),(1.19,.004,.26,iron),(1.32,.005,.015,gold)]:
    pin((.203,.274,z),Z,r,d,m,12)
def hinge(p,r,w):
    for k,d,m in [(1,w,iron),(.91,w+.014,steel),(.75,w+.018,trim),
                  (.62,w+.023,gold),(.49,w+.027,iron),(.21,w+.029,steel)]:
        pin(p,X,k*r,d,m,24)
def strut(a,b,w,h,m):
    a,b=V(a),V(b)
    axis=(b-a).normalized()
    u=X.cross(axis)
    loft([[p+X*i*w/2+u*j*h/2 for i,j in [(-1,-1),(1,-1),(1,1),(-1,1)]]
          for p in [a,b]],m,.003)
for s in [-1,1]:
    group='Left leg' if s>0 else 'Right leg'
    x=s*.18
    hip=V((x,.065,.689))
    knee=V((x,.221,.491))
    ankle=V((x,-.035,.146))
    hinge(hip,.081,.081)
    hinge(knee,.043,.081)
    hinge(ankle,.034,.064)
    for a,c,k in [(hip,knee,1),(knee,ankle,-1)]:
        v=c-a
        normal=X.cross(v.normalized())*k
        strut(a,c,.047,.052,iron)
        for side in [-1,1]:
            offset=X*side*.031
            strut(a+offset,c+offset,.016,.05,trim)
            strut(a+.27*v+offset*1.28,c-.24*v+offset*1.28,.003,.018,rubber)
            for t in (.2,.8):
                screw(a+offset*1.3+v*t,side*X)
        start=a+.145*v+normal*.043
        end=a+.845*v+normal*.043
        for t in (start,end):
            pipe([t,t-normal*.04],.014,iron)
        pipe([start,end],.012,steel)
        pipe([start,start+.32*(end-start)],.018,iron)
        for t in (0,.32,.92,1):
            pin(start+t*(end-start),v,.021,.012,gold)
        pipe([start+(.33+.59*i/72)*(end-start)+.017*(X*cos(i*pi/6)+normal*sin(i*pi/6))
              for i in range(73)],.0035,gold,6)
    for j in (-1,1):
        u=x+.018*j
        arc([(u,.21,.492),(u,.146,.438),(u,.103,.34),(u,-.069,.169),(u,-.04,.124)],.008,rubber)
    strut(ankle,(x,-.073,.068),.057,.057,iron)
    hinge((x,-.071,.072),.039,.109)
    for j in [-1,1]:
        u=x+.047*j
        plate(u,.05,[(-.061,.03),(-.185,.015),(-.192,.064),(-.115,.086),(-.06,.084)],trim,.005)
        plate(u,.047,[(-.19,.015),(-.269,.001),(-.239,.043),(-.192,.063)],olive,.004)
        box((u,-.143,.013),(.045,.112,.024),rubber)
        screw((u,-.135,.082),Z)
        pin((u,-.113,.051),X,.013,.057,steel)
    plate(x,.079,[(-.055,.045),(-.029,.094),(.082,.061),(.106,.001),(.042,.002)],trim,.006)
    box((x,.045,.014),(.072,.078,.028),rubber)
    pin((x,.019,.049),X,.016,.09,steel)
# Save independently editable hardware before batching the runtime mesh.
bpy.context.preferences.filepaths.save_version=0
# Tileable painted enamel, planar UVs projected by dominant normal.
import numpy as np
rng=np.random.default_rng(7)
N=384 if not lite else 128
im=bpy.data.images.new('Speckled field enamel',width=N,height=N)
pixels=np.ones((N,N,4),dtype=np.float32)
grain=rng.normal(0,.044,(N,N,1))
for k in [8,16,32]:
    grain+=rng.normal(0,.009,(k,k,1)).repeat(N//k,0).repeat(N//k,1)
pixels[:,:,:3]=[.442,.407,.292]+grain
for i in range(N*3):
    x,y=rng.integers(0,N,2)
    pixels[x:x+1,y:y+rng.integers(1,5),:3]=[.24,.17,.10] if i%3 else [.68,.55,.36]
im.pixels.foreach_set(pixels.clip(0,1).ravel())
im.pack()
tree=olive.node_tree
tex=tree.nodes.new('ShaderNodeTexImage')
tex.image=im
uv_node=tree.nodes.new('ShaderNodeUVMap')
uv_node.uv_map='UVMap'
tree.links.new(uv_node.outputs[0],tex.inputs[0])
tree.links.new(tex.outputs[0],tree.nodes.get('Principled BSDF').inputs['Base Color'])
for o in S.objects:
    if o.type!='MESH' or o.active_material!=olive: continue
    data=o.data
    uv=data.uv_layers.new(name='UVMap')
    for face in data.polygons:
        a=max(range(3),key=lambda i:abs(face.normal[i]))
        for idx in face.loop_indices:
            co=data.vertices[data.loops[idx].vertex_index].co
            uv.data[idx].uv=(co[(a+1)%3]*3,co[(a+2)%3]*3)
if not lite: bpy.ops.wm.save_as_mainfile(filepath=str(root/'Kite07.blend'),compress=True)
bpy.ops.object.select_all(action='SELECT')
bpy.context.view_layer.objects.active=next(iter(S.objects))
bpy.ops.object.convert(target='MESH',keep_original=False)
bpy.ops.object.join()
robot=bpy.context.object
robot.name='KITE 07'
robot.data.uv_layers.active_index=0
robot.data.uv_layers[0].active_render=True
robot.data.update()
bpy.context.view_layer.update()
print('GEOMETRY',len(robot.data.vertices),sum(len(p.vertices)-2 for p in robot.data.polygons))
bpy.ops.export_scene.gltf(filepath=str(root/('Kite07-Lite.glb' if lite else 'Kite07.glb')),export_format='GLB',use_selection=True,
                         export_cameras=False,export_animations=False)


if lite: sys.exit(0)
def aim(o,target):
    o.rotation_euler=(V(target)-o.location).to_track_quat('-Z','Y').to_euler()
S.world=bpy.data.worlds.new('Studio')
S.world.color=(.55,.52,.48)
for pos,power,size,color in [((-2,-2,3),170,2,(1,.84,.67)),((2,-1,2),115,1.6,(.8,.9,1)),((0,2,2),200,1.3,(1,.77,.54))]:
    bpy.ops.object.light_add(type='AREA',location=pos)
    l=bpy.context.object
    l.data.energy=power
    l.data.size=size
    l.data.color=color
    aim(l,(0,0,.7))
bpy.ops.mesh.primitive_plane_add(size=200,location=(0,0,-.001))
bpy.context.object.data.materials.append(material('Floor',(.043,.033,.029),.1,.61))
bpy.ops.object.camera_add()
cam=S.camera=bpy.context.object
cam.data.type='ORTHO'
cam.data.ortho_scale=1.55
def render(i,path,width):
    angle=i*pi/4
    cam.location=(sin(angle)*5,-cos(angle)*5,1.27) if i!=8 else (0,-.0001,6)
    aim(cam,(0,0,.665))
    S.render.resolution_x=width
    S.render.resolution_y=int(width*1.33)
    S.render.filepath=str(root/path)
    bpy.ops.render.render(write_still=True)
S.cycles.samples=20
render(1,'preview.png',960)
S.cycles.samples=5
if 'all' in sys.argv:
    for i in range(9):
        render(i,'review/'+str(i)+' '+['Front','Front left','Left','Rear left','Rear','Rear right','Right','Front right','Top'][i]+'.png',360)
