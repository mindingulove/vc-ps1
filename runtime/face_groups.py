"""Conservative backface bounds for batches of similarly oriented rigid faces."""
from collections import defaultdict
from math import sqrt,floor
def face_groups(points,faces,indices):
    batches=defaultdict(list)
    for i in indices:
        a,b,c=(points[j][:3] for j in faces[i][:3])
        u=[b[k]-a[k] for k in range(3)];v=[c[k]-a[k] for k in range(3)]
        normal=[u[(k+1)%3]*v[(k+2)%3]-u[(k+2)%3]*v[(k+1)%3] for k in range(3)]
        norm=sqrt(sum(n*n for n in normal))
        if not norm:continue
        normal=[n*256/norm for n in normal]
        key=tuple(round(n/64)*64 for n in normal)
        batches[key].append((i,floor(sum(n*x for n,x in zip(normal,a)))))
    order=[];bounds=[]
    for normal,items in batches.items():
        bounds.append((*normal,len(order),len(items),min(h for i,h in items)))
        order.extend(i for i,h in items)
    return order,bounds

def write_groups(f,name,bounds):
    print(f'static const struct FaceGroup {name}[]={{',file=f)
    for row in bounds:print('{%d,%d,%d,%d,%d,%d},'%row,file=f)
    print('};',file=f)
