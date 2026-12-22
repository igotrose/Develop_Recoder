import sys
from pathlib import Path
import numpy as np
for name in sys.argv[1:]:
    frames=np.fromfile(name+'.y',np.uint8).reshape(-1,150,200)
    image=np.fromfile(name+'.nv12',np.uint8)[:1920000]
    print(name,len(frames),'mean',round(image.mean(),3),'Y>=250%',round(100*(image>=250).mean(),3))
    for label,left,top,right,bottom in [('wall',945,655,1110,730),('ceiling',480,381,640,518),('dark',587,531,729,638),('desk',125,525,180,635)]:
        tile=frames[:,(top+7)//8:(bottom+7)//8,(left+7)//8:(right+7)//8]
        print(label,'mean, median temporal sigma, frame-mean sigma', *(round(n,3) for n in (tile.mean(),np.median(tile.std(axis=0)),tile.mean(axis=(1,2)).std())))
