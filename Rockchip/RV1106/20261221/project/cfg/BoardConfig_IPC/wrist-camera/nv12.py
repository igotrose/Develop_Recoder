"""Display the full-range BT.601 NV12 output from the R1 ISP. No enhancement."""
import cv2, sys
import numpy as np
from pathlib import Path
for name in sys.argv[1:]:
    p=Path(name)
    a=np.fromfile(p,np.uint8).reshape(1800,1600)
    y=a[:1200].astype(np.float32)
    uv=a[1200:].reshape(600,800,2)
    u,v=cv2.resize(uv,(1600,1200),interpolation=cv2.INTER_LINEAR).astype(np.float32).transpose(2,0,1)-128
    bgr=np.stack((y+1.772*u,y-.344136*u-.714136*v,y+1.402*v),axis=-1)
    img=np.clip(np.rint(bgr),0,255).astype(np.uint8)
    print(p,'Y percentiles',np.percentile(y,[0,1,10,50,90,99,100]),'Y>=250 %',round((y>=250).mean()*100,3))
    for tag,sl in [('center',np.s_[250:950,450:1150]),('wall',np.s_[655:685,930:990]),('dark',np.s_[420:475,695:810])]:
        print(tag,'BGR',img[sl].mean((0,1)).round(2),'Y std',round(y[sl].std(),2))
    assert cv2.imwrite(str(p.with_suffix('.png')),img)
    assert cv2.imwrite(str(p.with_suffix('.jpg')),cv2.resize(img,(720,540),interpolation=cv2.INTER_AREA),[cv2.IMWRITE_JPEG_QUALITY,95])
