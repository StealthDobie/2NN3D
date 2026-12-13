"""Convert the source Spectral GT RS GLB into a batched 2NN3D vehicle. See hero-credits.md."""
import json, struct
from pathlib import Path
import numpy as np
s=Path('source.glb').read_bytes()
ln=struct.unpack_from('<I',s,12)[0]
src=json.loads(s[20:20+ln]); raw=memoryview(s)[28+ln:]
keys=[0,1,2,2,3,0,2,3,4,2,2,3,5,2,4,2,5,6,7,2,3,3,4]
material=[('Sapphire paint',[.018,.105,.30],.57,.27),('Smoked glazing',[.013,.035,.055],.18,.20),('Rubber and graphite',[.022,.026,.034],.10,.55),('Machined alloy',[.26,.30,.37],.79,.32),('Running light',[.006,.13,.35],0,.23),('Copper and amber',[.30,.085,.011],.40,.33),('Headlamp',[.65,.8,.98],0,.21),('Tail lamp',[.42,.007,.015],0,.22)]
emissive={4:[.02,.42,.95],6:[.54,.75,1],7:[1,.015,.039]}
def accessor(i):
 a=src['accessors'][i];v=src['bufferViews'][a['bufferView']];dt=np.dtype({5123:'<u2',5125:'<u4',5126:'<f4'}[a['componentType']]);n={'SCALAR':1,'VEC3':3}[a['type']]
 return np.ndarray((a['count'],n),dtype=dt,buffer=raw,offset=v.get('byteOffset',0)+a.get('byteOffset',0),strides=(v.get('byteStride',n*dt.itemsize),dt.itemsize))
def transform(node):
 x,y,z,w=node.get('rotation',[0,0,0,1]);m=np.eye(4)
 m[:3,:3]=np.array([[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],[2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],[2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]])*node.get('scale',[1,1,1])
 m[:3,3]=node.get('translation',[0,0,0]);return m
pieces=[[] for _ in material]
# Skip cabin trim and mechanical parts behind the shell, grille and wheel faces.
skip=(
 'engine', 'cockpit', 'seat', 'dashboard', 'steering', 'suspension', 'coolant',
 'tread', 'hinge', 'badge', 'interior', 'pedal', 'lower_control_arm',
 'upper_control_arm', 'toe_link', 'damper', 'coil_spring', 'front_subframe',
 'rear_subframe', 'radiator', 'center_tunnel', 'door_panel', 'rear_view_mirror',
 'shift_selector', 'brake_hat', 'brake_line',
)
def visit(i,world,hidden=False):
 n=src['nodes'][i]; world=world@transform(n);hidden=hidden or any(t in n.get('name','').lower() for t in skip)
 if 'mesh' in n and not hidden:
  for p in src['meshes'][n['mesh']]['primitives']:
   a=p['attributes']; pos=accessor(a['POSITION'])@world[:3,:3].T+world[:3,3]
   nr=accessor(a['NORMAL'])@np.linalg.inv(world[:3,:3])
   tri=accessor(p['indices']).reshape((-1,3))
   if np.linalg.det(world[:3,:3])<0:tri=tri[:,::-1]
   pieces[keys[p['material']]].append((pos[:,[2,1,0]]*[1,1,-1], nr[:,[2,1,0]]*[1,1,-1], tri))
 for child in n.get('children',[]):visit(child,world,hidden)
for i in src['scenes'][0]['nodes']:visit(i,np.eye(4))
allpos=np.concatenate([p for group in pieces for p,n,t in group]);lo=allpos.min(axis=0);hi=allpos.max(axis=0); scale=1.96/(hi[2]-lo[2]); center=(lo+hi)/2;center[1]=lo[1]
out={'asset':{'version':'2.0','generator':'Spectral GT RS material batching'},'scene':0,'scenes':[{'nodes':[0]}],'nodes':[{'mesh':0}],'meshes':[{'primitives':[]}],'materials':[],'bufferViews':[],'accessors':[],'buffers':[]};buf=bytearray()
def save(a, component, kind, bounds=False):
 buf.extend(b'\0'*(-len(buf)%4)); off=len(buf);buf.extend(a.tobytes()); i=len(out['accessors'])
 out['bufferViews'].append({'buffer':0,'byteOffset':off,'byteLength':a.nbytes})
 item={'bufferView':i,'componentType':component,'count':len(a),'type':kind}
 if bounds:item.update(min=a.min(axis=0).tolist(),max=a.max(axis=0).tolist())
 out['accessors'].append(item);return i
total=0
for k,((name,col,metal,rough),group) in enumerate(zip(material,pieces)):
 if not group:continue
 ps=[];ns=[];ts=[];offset=0
 for p,n,t in group:
  ps.append((p-center)*scale+[0,-.55,0]);ns.append(n/np.linalg.norm(n,axis=1,keepdims=True).clip(1e-8));ts.append(t.astype(int)+offset);offset+=len(p)
 p=np.vstack(ps);n=np.vstack(ns);t=np.vstack(ts)
 # Preserve the thin lamp faces and their distinct silhouette vertices.
 step=.003 if k in emissive else .021
 key=np.hstack((np.rint(p/step),np.rint(n*4))).astype(np.int32)
 _, idx, inverse=np.unique(key,axis=0,return_index=True,return_inverse=True)
 t=inverse[t];t=t[(t[:,0]!=t[:,1])&(t[:,1]!=t[:,2])&(t[:,2]!=t[:,0])]
 t=t[np.sort(np.unique(np.sort(t,axis=1),axis=0,return_index=True)[1])]
 used,inverse=np.unique(t,return_inverse=True);t=inverse.astype('<u2' if len(used)<=65535 else '<u4');p=p[idx[used]].astype('<f4');n=n[idx[used]].astype('<f4');t=t.reshape(-1);total+=len(t)//3
 mat={'name':name,'pbrMetallicRoughness':{'baseColorFactor':[*col,1],'metallicFactor':metal,'roughnessFactor':rough}}
 if k in emissive:mat['emissiveFactor']=emissive[k]
 out['meshes'][0]['primitives'].append({'attributes':{'POSITION':save(p,5126,'VEC3',True),'NORMAL':save(n,5126,'VEC3')},'indices':save(t,5123 if t.itemsize==2 else 5125,'SCALAR'),'material':len(out['materials'])})
 out['materials'].append(mat)
out['buffers']=[{'byteLength':len(buf)}];buf.extend(b'\0'*(-len(buf)%4));j=json.dumps(out,separators=(',',':')).encode();j+=b' '*(-len(j)%4)
Path('car.glb').write_bytes(struct.pack('<4sIII4s',b'glTF',2,28+len(j)+len(buf),len(j),b'JSON')+j+struct.pack('<I4s',len(buf),b'BIN\0')+buf)
print(total,'triangles',Path('car.glb').stat().st_size,'bytes')
