"""Run inside the BSP build directory on the 223 host."""
from pathlib import Path
import hashlib, subprocess, sys
def fdt(*args):
    return subprocess.check_output(['fdtget', *map(str,args)],text=True).strip()
def nums(f,node,key):
    return [int(v) for v in fdt('-t','u',f,node,key).split()]
def check(v,label):
    if not v: raise ValueError(label)
    print('PASS',label)
fit=Path(sys.argv[1])
blob=fit.read_bytes()
check(2000000<len(blob)<=8388608, 'boot partition capacity')
nodes=fdt('-l',fit,'/images').split()
check({'fdt','kernel'}<=set(nodes),'FIT kernel + FDT')
dt=Path(sys.argv[2])
for name in nodes:
    node='/images/'+name
    size,=nums(fit,node,'data-size')
    pos,=nums(fit,node,'data-position')
    data=blob[pos:pos+size]
    hashes=[h for h in fdt('-l',fit,node).split() if h.startswith('hash')]
    check(hashes and len(data)==size, name+' length and hash presence')
    for h in hashes:
        path=node+'/'+h
        algo=fdt(fit,path,'algo')
        ref=bytes.fromhex(''.join(x.zfill(2) for x in fdt('-t','bx',fit,path,'value').split()))
        check(hashlib.new(algo,data).digest()==ref,name+' '+algo)
    if name=='fdt': dt.write_bytes(data)
check(fdt(dt,'/','model')=='Xingtun Wrist R1','Wrist R1')
cmd=fdt(dt,'/chosen','bootargs').split()
check({'root=ubi0:rootfs','ubi.mtd=4','rootfstype=ubifs','rk_dma_heap_cma=32M'}<=set(cmd) and sum(x.startswith('root=') for x in cmd)==1,'UBI mtd4 and DMA heap')
check(fdt(dt,'/usbdrd/usb@ffb00000','dr_mode')=='peripheral','USB ADB device mode')
check(nums(dt,'/fiq-debugger','rockchip,baudrate')==[115200],'console')
check(nums(dt,'/clock-controller@ff3a0000','assigned-clock-rates')[2]==816000000,'816MHz')
for n in ['spi@ffac0000','mmc@ff9a0000','serial@ff4a0000','i2c@ff470000','i2c@ff470000/sc235hgs@30','csi2-dphy-hw@ff3e8000','csi2-dphy0','mipi-csi2@ffa20000','rkcif@ffa10000','rkcif-mipi-lvds','rkcif-mipi-lvds-sditf','rkisp@ffa00000','rkisp-vir0']:
    check(fdt(dt,'/'+n,'status')=='okay',n)
for alias,node in [('serial0','/serial@ff4a0000'),('i2c4','/i2c@ff470000')]:
    check(fdt(dt,'/aliases',alias)==node,alias)
def idof(n): return nums(dt,n,'phandle')[0]
s='/i2c@ff470000/sc235hgs@30'
check(nums(dt,s,'reg')==[48] and fdt(dt,s,'compatible')=='smartsens,sc235hgs','sensor 0x30')
check(nums(dt,s,'reset-gpios')[1:]==[27,1],'reset active low')
check(nums(dt,s+'/port/endpoint','data-lanes')==[1,2],'two lanes')
for name,uv,pin in [('dovdd',1800000,27),('dvdd',1200000,23),('avdd',2800000,22)]:
    n='/cam-'+name
    check(nums(dt,s,name+'-supply')==[idof(n)] and nums(dt,n,'regulator-min-microvolt')==[uv] and nums(dt,n,'gpio')[1:]==[pin,0],name)
print(hashlib.sha256(blob).hexdigest(),fit)
