import numpy as np
for variant in ('off', 'on'):
    frames=np.fromfile(variant+'.y', np.uint8).reshape(90,150,200)
    for name,y0,y1,x0,x1 in [('wall',655,685,930,990),('ceiling',420,465,605,650),('dark',510,540,645,700)]:
        tile=frames[:,(y0+7)//8:(y1+7)//8,(x0+7)//8:(x1+7)//8]
        print(variant,name,tile.shape, 'mean',round(tile.mean(),3),'median temporal sigma', round(np.median(tile.std(axis=0)),3))
