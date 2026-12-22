"""Decode one 1600x1200 BG10 packed RK CIF frame to a diagnostic PNG."""
from pathlib import Path
import sys
import numpy as np
import cv2
p=Path(sys.argv[1])
a=np.fromfile(p,np.uint8).reshape(1200,2048)[:,:2000].reshape(1200,400,5).astype(np.uint64)
v=sum(a[:,:,i] << (8*i) for i in range(5))
raw=np.stack([(v >> (10*i)) & 1023 for i in range(4)],axis=2).reshape(1200,1600).astype(np.uint16)
print('RAW quantiles 0/1/50/99/100%',np.percentile(raw,[0,1,50,99,100]),'saturation %',round((raw>=1020).mean()*100,3))
bgr=cv2.cvtColor(raw,cv2.COLOR_BayerBGGR2BGR).astype(np.float32)
print('BGR means',bgr.mean(axis=(0,1)))
print('central raw median - 64',np.median(raw[300:900,500:1100])-64,'ROI mid gray',np.median(raw[655:685,930:990])-64,'ROI ceiling',np.median(raw[430:520,660:810])-64)
linear=np.maximum(bgr-64,0)*np.array([1.55,1,1.75])
img=np.rint(255*np.clip(linear/460,0,1)**(1/2.2)).astype(np.uint8)
assert cv2.imwrite(str(p.with_suffix('.png')),img)
assert cv2.imwrite(str(p.with_suffix('.thumb.jpg')),cv2.resize(img,(480,360),interpolation=cv2.INTER_AREA))
