// SPDX-License-Identifier: MIT
// RV1106 R1 SC235HGS: V4L2 multi-planar capture, one packed RAW10 plane.
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <linux/v4l2-subdev.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>
static volatile sig_atomic_t done;
static void finish(int s) { (void)s; done=1; }
static void die(const char *msg) { perror(msg); exit(1); }
static void call(int fd, unsigned long cmd, void *p, const char *name)
{
    int r;
    do r=ioctl(fd,cmd,p); while (r<0 && errno==EINTR);
    if (r<0) die(name);
}
#define IO(f,c,p) call(f,c,p,#c)
static int node(const char *needle)
{
    char path[128],buf[128],entry[48];
    for(int i=0;i<64;i++) {
        snprintf(entry,sizeof entry,"%s%d",needle[0]=='s'?"video":"v4l-subdev",i);
        snprintf(path,sizeof path,"/sys/class/video4linux/%s/name",entry);
        FILE *f=fopen(path,"r");
        if(!f) continue;
        int found=fgets(buf,sizeof buf,f) && strstr(buf,needle);
        fclose(f);
        if(!found) continue;
        snprintf(path,sizeof path,"/dev/%s",entry);
        int fd=open(path,O_RDWR|O_NONBLOCK);
        if(fd<0) die(path);
        printf("%s %s",path,buf);
        return fd;
    }
    fprintf(stderr,"Missing node: %s\n",needle);
    exit(1);
}
static void frame_rate(int sub,const char *arg)
{
    struct v4l2_subdev_frame_interval fi={0};
    if(arg) {
        if(strcmp(arg,"20") && strcmp(arg,"30") && strcmp(arg,"60")) {
            fprintf(stderr,"fps must be 20, 30 or 60\n");
            exit(1);
        }
        fi.interval.numerator=1;
        fi.interval.denominator=atoi(arg);
        IO(sub,VIDIOC_SUBDEV_S_FRAME_INTERVAL,&fi);
    }
    IO(sub,VIDIOC_SUBDEV_G_FRAME_INTERVAL,&fi);
    printf("interval=%u/%u s\n",fi.interval.numerator,fi.interval.denominator);
    if(arg && (!fi.interval.numerator ||
        (unsigned long long)fi.interval.numerator*atoi(arg)!=fi.interval.denominator)) {
        fprintf(stderr,"frame interval readback mismatch\n");
        exit(1);
    }
}
/* RAW10 on R1 uses little-endian groups of four pixels in five bytes.
 * Use the green at (4k+1, even row) on a sparse grid within the lens circle.
 * Ignore the dark rim and limit the contribution of bright lamps. */
static unsigned meter(const unsigned char *raw, unsigned stride, unsigned *clip)
{
    unsigned sum=0, samples=0, saturated=0;
    for(int y=8;y<1200;y+=16) {
        const unsigned char *row=raw+y*stride;
        for(int x=8;x<1600;x+=16) {
            int dx=x-800,dy=y-600;
            if(dx*dx+dy*dy>530*530) continue;
            const unsigned char *q=row+x/4*5;
            unsigned green=(q[1]>>2)|((q[2]&15u)<<6);
            if(green>=1016) saturated++;
            unsigned signal=green>64?green-64:0;
            sum+=signal>512?512:signal;
            samples++;
        }
    }
    *clip=(saturated*1000+samples/2)/samples;
    return (sum+samples/2)/samples;
}

static int control(int fd,unsigned id)
{
    struct v4l2_control c={.id=id};
    IO(fd,VIDIOC_G_CTRL,&c);
    return c.value;
}
static void set_control(int fd,unsigned id,int value)
{
    struct v4l2_control c={.id=id,.value=value};
    IO(fd,VIDIOC_S_CTRL,&c);
}
static int exposure_limit(int fd)
{
    struct v4l2_queryctrl q={.id=V4L2_CID_EXPOSURE};
    IO(fd,VIDIOC_QUERYCTRL,&q);
    return q.maximum;
}

/* At 60 fps, the shortest supported frame, 10 ms is 3/5 of VTS.
 * Minimum VBLANK is invariant across live fps changes. Use it to follow
 * both XT01 timing revisions without hard-coding a sensor line rate. */
static int mains_period_lines(int sub,unsigned height)
{
    struct v4l2_queryctrl q={.id=V4L2_CID_VBLANK};
    IO(sub,VIDIOC_QUERYCTRL,&q);
    if(q.minimum<0 || q.minimum>65535) {
        fprintf(stderr,"invalid minimum VBLANK %d\n",q.minimum);
        exit(1);
    }
    return ((height+q.minimum)*3+2)/5;
}
enum { UNITY=32, MAX_GAIN=12*UNITY, TARGET=112 };
static int auto_update(int sub,const unsigned char *raw,unsigned stride,unsigned n,int settling,int period)
{
    unsigned clipped;
    int light=meter(raw,stride,&clipped);
    int lines=control(sub,V4L2_CID_EXPOSURE);
    int gain=control(sub,V4L2_CID_ANALOGUE_GAIN);
    int limit=exposure_limit(sub);
    int ticks=limit/period;
    int ceiling=ticks?ticks*period:limit;
    int product=lines*gain;
    int next=product;

    /* Allow four frames for control latency. Limit steps to 2x in either
     * direction and leave a deadband to avoid chasing small fluctuations. */
    if(abs(light-TARGET)>7) {
        int ratio=TARGET*256/(light?light:1);
        if(ratio<128) ratio=128;
        if(ratio>512) ratio=512;
        next=(int)(((long long)product*ratio+128)/256);
    }
    if(next<UNITY) next=UNITY;
    if(next>ceiling*MAX_GAIN) next=ceiling*MAX_GAIN;
    int shutter=(next+UNITY/2)/UNITY;
    if(shutter>ceiling) shutter=ceiling;
    if(shutter>=period) shutter=shutter/period*period;
    int ag=(next+shutter/2)/shutter;
    if(ag<UNITY) ag=UNITY;
    if(shutter!=lines) set_control(sub,V4L2_CID_EXPOSURE,shutter);
    if(ag!=gain) set_control(sub,V4L2_CID_ANALOGUE_GAIN,ag);
    int changed=lines!=shutter || gain!=ag;
    if(n<=36 || n%60==0 || settling || changed)
        printf("ae frame=%u green=%d clip_permille=%u lines=%d gain32=%d next=%d/%d\n",
               n,light,clipped,lines,gain,shutter,ag);
    return changed;
}

int main(int argc,char **argv)
{
    if(argc==3 && !strcmp(argv[1],"--fps")) {
        int sub=node("_sc235hgs ");
        frame_rate(sub,argv[2]);
        close(sub);
        return 0;
    }
    if(argc<2 || argc>5){
        fprintf(stderr,"usage: r1-raw frames(0=until SIGTERM) [output.raw|-] [exposure_lines|auto|-] [20|30|60]\n"
                       "       r1-raw --fps 20|30|60\n");
        return 1;
    }
    int count=atoi(argv[1]);
    if(count<0 || (count==0 && strcmp(argv[1],"0"))) return 1;
    setbuf(stdout,NULL);
    signal(SIGINT,finish); signal(SIGTERM,finish);
    int fd=node("stream_cif_mipi_id0");
    int sub=node("_sc235hgs ");
    struct v4l2_format fmt={.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE};
    struct v4l2_pix_format_mplane *p=&fmt.fmt.pix_mp;
    p->width=1600; p->height=1200; p->pixelformat=V4L2_PIX_FMT_SBGGR10;
    p->field=V4L2_FIELD_NONE;
    IO(fd,VIDIOC_S_FMT,&fmt);
    unsigned size=p->plane_fmt[0].sizeimage;
    printf("%ux%u %.4s stride=%u size=%u planes=%u\n",p->width,p->height,
        (char*)&p->pixelformat,p->plane_fmt[0].bytesperline,size,p->num_planes);
    if(p->width!=1600 || p->height!=1200 || p->pixelformat!=V4L2_PIX_FMT_SBGGR10 ||
        p->plane_fmt[0].bytesperline!=2048 || p->num_planes!=1 || size!=2457600) return 2;
    frame_rate(sub,argc>4?argv[4]:NULL);
    int automatic=argc>3 && !strcmp(argv[3],"auto");
    if(argc>3 && !automatic && strcmp(argv[3],"-"))
        set_control(sub,V4L2_CID_EXPOSURE,atoi(argv[3]));
    int period=automatic?mains_period_lines(sub,p->height):0;
    if(automatic) printf("10ms=%d lines\n",period);
    int saved_lines=control(sub,V4L2_CID_EXPOSURE);
    int saved_gain=control(sub,V4L2_CID_ANALOGUE_GAIN);
    printf("exposure=%d gain32=%d auto=%d\n",saved_lines,saved_gain,automatic);
    struct v4l2_requestbuffers req={.count=4,.type=fmt.type,.memory=V4L2_MEMORY_MMAP};
    IO(fd,VIDIOC_REQBUFS,&req);
    void *maps[4];
    if(req.count>4 || req.count<2) return 3;
    for(unsigned i=0;i<req.count;i++){
        struct v4l2_plane plane={0};
        struct v4l2_buffer b={.type=req.type,.memory=req.memory,.length=1,.m.planes=&plane,.index=i};
        IO(fd,VIDIOC_QUERYBUF,&b);
        if(plane.length<size) return 4;
        maps[i]=mmap(NULL,plane.length,PROT_READ|PROT_WRITE,MAP_SHARED,fd,plane.m.mem_offset);
        if(maps[i]==MAP_FAILED) die("mmap");
        IO(fd,VIDIOC_QBUF,&b);
    }
    IO(fd,VIDIOC_STREAMON,&req.type);
    int settling=0;
    unsigned prev=0, gaps=0, errors=0, n=0;
    long long first=0,last=0,min=1000000000,max=0;
    while(!done && (!count || n<(unsigned)count)) {
        struct pollfd ev={.fd=fd,.events=POLLIN};
        int r=poll(&ev,1,3000);
        if(r<0 && errno==EINTR) continue;
        if(r<0) die("poll");
        if(!r) {fprintf(stderr,"capture timeout\n");errors++;break;}
        struct v4l2_plane plane={0};
        struct v4l2_buffer b={.type=req.type,.memory=req.memory,.length=1,.m.planes=&plane};
        IO(fd,VIDIOC_DQBUF,&b);
        if(b.index>=req.count) return 5;
        long long ts=b.timestamp.tv_sec*1000000LL+b.timestamp.tv_usec;
        if(n) {
            if(b.sequence!=prev+1) gaps++;
            if(ts-last<min) min=ts-last;
            if(ts-last>max) max=ts-last;
        } else first=ts;
        last=ts; prev=b.sequence; n++;
        if(plane.bytesused!=size || (b.flags&V4L2_BUF_FLAG_ERROR)) errors++;
        else if(automatic && n%4==0 && (!count || n<(unsigned)count))
            settling=auto_update(sub,maps[b.index],p->plane_fmt[0].bytesperline,n,settling,period);
        if(n<=3 || !(n%100) || n==(unsigned)count)
            printf("frame=%u seq=%u ts_us=%lld bytes=%u gaps=%u errors=%u\n",
                n,prev,ts,plane.bytesused,gaps,errors);
        if(n==(unsigned)count && argc>=3 && strcmp(argv[2],"-") && plane.bytesused==size) {
            FILE *f=fopen(argv[2],"wb");
            if(!f || fwrite(maps[b.index],1,size,f)!=size || fclose(f)) die("raw output");
        }
        IO(fd,VIDIOC_QBUF,&b);
    }
    IO(fd,VIDIOC_STREAMOFF,&req.type);
    if(automatic) {
        int limit=exposure_limit(sub);
        set_control(sub,V4L2_CID_EXPOSURE,saved_lines>limit?limit:saved_lines);
        set_control(sub,V4L2_CID_ANALOGUE_GAIN,saved_gain);
    }
    printf("frames=%u fps=%.3f min_us=%lld max_us=%lld gaps=%u errors=%u\n",
        n,last>first?(n-1)*1000000.0/(last-first):0.0,min,max,gaps,errors);
    close(sub);close(fd);
    return errors || gaps || !n || (count && n!=(unsigned)count);
}
