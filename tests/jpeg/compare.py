import sys,subprocess,io
from PIL import Image, ImageChops
import numpy as np
def run(img, name, **kw):
    img.save("/tmp/friday-jpeg-%s.jpg"%name, "JPEG", **kw)
    r=subprocess.run(["/tmp/friday-jpeg-host","/tmp/friday-jpeg-%s.jpg"%name,"/tmp/friday-jpeg-%s.ppm"%name],capture_output=True,text=True)
    if r.returncode: print(name,"DECODE FAILED"); return False
    a=np.asarray(Image.open("/tmp/friday-jpeg-%s.jpg"%name).convert("RGB")).astype(int); b=np.asarray(Image.open("/tmp/friday-jpeg-%s.ppm"%name)).astype(int)
    a=a if a.shape==b.shape else np.asarray(Image.fromarray(a.astype('uint8')).resize((b.shape[1],b.shape[0]),Image.BOX)).astype(int)
    d=np.abs(a-b); print(name, "mean err %.2f max %d"%(d.mean(), d.max())); return d.mean()<3.0
rng=np.random.RandomState(1)
# photo-like test image: gradients + noise + shapes
W,H=203,157
y,x=np.mgrid[0:H,0:W]
arr=np.stack([(x*255//W),(y*255//H),((x+y)*255//(W+H))],-1).astype(np.uint8)
arr=np.clip(arr+rng.randint(-20,20,arr.shape),0,255).astype(np.uint8)
arr[40:90,60:140]=[200,30,30]
img=Image.fromarray(arr)
ok=True
for sub in (0,1,2):
    ok&=run(img,"base%d"%sub,quality=85,subsampling=sub)
    ok&=run(img,"prog%d"%sub,quality=85,subsampling=sub,progressive=True)
ok&=run(img.convert("L"),"progL",quality=90,progressive=True)
try:
    ok&=run(img,"progRST",quality=80,progressive=True,restart_marker_blocks=4)
    ok&=run(img,"baseRST",quality=80,restart_marker_blocks=4)
except Exception as e: print("RST test skipped:",e)
big=Image.fromarray(np.clip(np.repeat(np.repeat(arr,10,0),10,1),0,255).astype(np.uint8))   # 2030x1570 -> downscaled by 2
ok&=run(big.resize((2030,1570)),"progBig",quality=85,progressive=True)
print("ALL OK" if ok else "SOME FAILED")
sys.exit(0 if ok else 1)
