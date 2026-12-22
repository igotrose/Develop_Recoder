// SPDX-License-Identifier: MIT
// RV1106 R1 SC235HGS: RKAIQ linear 20/30/60 fps and ISP32 mainpath NV12.
#include <errno.h>
#include <limits.h>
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
#include <rk_aiq_user_api2_sysctl.h>
#include <rk_aiq_user_api2_imgproc.h>
#include <rk_aiq_user_api2_ae.h>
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
static char sensor[64];
static int node(const char *needle,int is_sensor)
{
    char path[128],buf[128],entry[48];
    for(int i=0;i<64;i++) {
        snprintf(entry,sizeof entry,"%s%d",is_sensor?"v4l-subdev":"video",i);
        snprintf(path,sizeof path,"/sys/class/video4linux/%s/name",entry);
        FILE *f=fopen(path,"r");
        if(!f) continue;
        int found=fgets(buf,sizeof buf,f) && strstr(buf,needle);
        fclose(f);
        if(!found) continue;
        buf[strcspn(buf,"\r\n")]=0;
        if(!is_sensor && strcmp(needle,buf)) continue;
        if(is_sensor) {
            if(strlen(buf)>=sizeof sensor) exit(1);
            strcpy(sensor,buf);
        }
        snprintf(path,sizeof path,"/dev/%s",entry);
        int fd=open(path,O_RDWR|O_NONBLOCK);
        if(fd<0) die(path);
        printf("%s %s\n",path,buf);
        return fd;
    }
    fprintf(stderr,"Missing node: %s\n",needle);
    exit(1);
}
/* Restore the caller's sensor settings only after RKAIQ releases the stream. */
static int sub=-1, fd=-1, started, streaming, saved;
static rk_aiq_sys_ctx_t *ctx;
static struct v4l2_control old[]={
    {.id=V4L2_CID_VBLANK}, {.id=V4L2_CID_EXPOSURE}, {.id=V4L2_CID_ANALOGUE_GAIN}
};

static int shutdown_isp(void)
{
    int failed=0;
    if(streaming) {
        enum v4l2_buf_type type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
        if(ioctl(fd,VIDIOC_STREAMOFF,&type)<0) { perror("streamoff"); failed=1; }
        streaming=0;
    }
    if(started && rk_aiq_uapi2_sysctl_stop(ctx,false)) {
        fprintf(stderr,"RKAIQ stop failed\n");
        failed=1;
    }
    started=0;
    if(ctx) rk_aiq_uapi2_sysctl_deinit(ctx);
    ctx=NULL;
    if(fd>=0) close(fd);
    fd=-1;
    if(saved) {
        for(unsigned i=0;i<sizeof old/sizeof old[0];i++)
            if(ioctl(sub,VIDIOC_S_CTRL,&old[i])<0) { perror("restore control"); failed=1; }
    }
    saved=0;
    if(sub>=0) close(sub);
    sub=-1;
    return failed;
}

static void cleanup(void) { (void)shutdown_isp(); }

static void check(int result, const char *where)
{
    if(result) {
        fprintf(stderr,"%s failed (%d)\n",where,result);
        exit(1);
    }
}
int main(int argc,char **argv)
{
    if(argc<2 || argc>5) {
        fprintf(stderr,"usage: r1-capture frames(0=until SIGTERM) [output.nv12|-] [20|30|60] [iqdir]\n");
        return 1;
    }
    char *end;
    errno=0;
    long count=strtol(argv[1],&end,10);
    if(errno || *end || end==argv[1] || count<0 || count>INT_MAX) return 1;
    const char *out=argc>=3?argv[2]:"-";
    const char *rate=argc>=4?argv[3]:"60";
    if(strcmp(rate,"20") && strcmp(rate,"30") && strcmp(rate,"60")) {
        fprintf(stderr,"ISP fps must be 20, 30 or 60. Use r1-raw for manual RAW capture.\n");
        return 1;
    }
    unsigned fps=atoi(rate);
    const char *dir=argc==5?argv[4]:"/etc/iqfiles";
    char iq[PATH_MAX];
    if(snprintf(iq,sizeof iq,"%s/sc235hgs_ZC-XT01_default.bin",dir)>=(int)sizeof iq)
        return 1;
    if(access(iq,R_OK)<0) die(iq);
    FILE *trigger=fopen("/sys/module/sc235hgs/parameters/trigger_mode","r");
    if(!trigger) die("trigger_mode");
    int mode;
    if(fscanf(trigger,"%d",&mode)!=1 || mode!=0) {
        fprintf(stderr,"Free-running SC235HGS required\n");
        fclose(trigger);
        return 1;
    }
    fclose(trigger);
    if(atexit(cleanup)) return 1;
    setbuf(stdout,NULL);
    signal(SIGINT,finish); signal(SIGTERM,finish);
    sub=node("_sc235hgs ",1);
    for(unsigned i=0;i<sizeof old/sizeof old[0];i++) IO(sub,VIDIOC_G_CTRL,&old[i]);
    saved=1;
    /* RKAIQ derives line time from minimum VTS. Prepare at native speed
     * and let its AE controller program the target frame length. */
    struct v4l2_subdev_frame_interval fi={.interval={1,60}};
    IO(sub,VIDIOC_SUBDEV_S_FRAME_INTERVAL,&fi);
    printf("ISP32 normal %u fps IQ=%s\n",fps,iq);
    ctx=rk_aiq_uapi2_sysctl_init(sensor,dir,NULL,NULL);
    if(!ctx) { fprintf(stderr,"RKAIQ init failed\n"); return 1; }
    check(rk_aiq_uapi2_sysctl_prepare(ctx,1600,1200,RK_AIQ_WORKING_MODE_NORMAL),"prepare");
    Uapi_ExpSwAttrV2_t attr={0};
    check(rk_aiq_user_api2_ae_getExpSwAttr(ctx,&attr),"read AE");
    attr.stAuto.stFrmRate.isFpsFix=1;
    attr.stAuto.stFrmRate.FpsValue=fps;
    check(rk_aiq_user_api2_ae_setExpSwAttr(ctx,attr),"set AE rate");
    check(rk_aiq_uapi2_sysctl_start(ctx),"start");
    started=1;
    fd=node("rkisp_mainpath",0);
    struct v4l2_format fmt={.type=V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE};
    struct v4l2_pix_format_mplane *p=&fmt.fmt.pix_mp;
    p->width=1600; p->height=1200; p->pixelformat=V4L2_PIX_FMT_NV12;
    p->field=V4L2_FIELD_NONE;
    IO(fd,VIDIOC_S_FMT,&fmt);
    unsigned size=p->plane_fmt[0].sizeimage;
    printf("%ux%u %.4s stride=%u size=%u planes=%u\n",p->width,p->height,
        (char*)&p->pixelformat,p->plane_fmt[0].bytesperline,size,p->num_planes);
    if(p->width!=1600 || p->height!=1200 || p->pixelformat!=V4L2_PIX_FMT_NV12 ||
        p->num_planes!=1 || p->plane_fmt[0].bytesperline!=1600 || size!=2880000) return 2;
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
    fi.interval.denominator=fps;
    IO(sub,VIDIOC_SUBDEV_S_FRAME_INTERVAL,&fi);
    IO(fd,VIDIOC_STREAMON,&req.type);
    streaming=1;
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
        if(n==15 || n%60==0 || n==(unsigned)count) {
            rk_aiq_wb_gain_t wb={0};
            int rc=rk_aiq_uapi2_getWBGain(ctx,&wb);
            struct v4l2_control exp={.id=V4L2_CID_EXPOSURE}, gain={.id=V4L2_CID_ANALOGUE_GAIN};
            IO(sub,VIDIOC_G_CTRL,&exp);
            IO(sub,VIDIOC_G_CTRL,&gain);
            IO(sub,VIDIOC_SUBDEV_G_FRAME_INTERVAL,&fi);
            if(rc || !fi.interval.numerator ||
               (unsigned long long)fps*fi.interval.numerator!=fi.interval.denominator) errors++;
            printf("AIQ frame=%u exp=%d gain32=%d wb=%d %.3f %.3f %.3f %.3f interval=%u/%u\n",
                n,exp.value,gain.value,rc,wb.rgain,wb.grgain,wb.gbgain,wb.bgain,
                fi.interval.numerator,fi.interval.denominator);
        }
        if(n<=3 || !(n%100) || n==(unsigned)count)
            printf("frame=%u seq=%u ts_us=%lld bytes=%u gaps=%u errors=%u\n",
                n,prev,ts,plane.bytesused,gaps,errors);
        if(n==(unsigned)count && strcmp(out,"-") && plane.bytesused==size) {
            FILE *f=fopen(out,"wb");
            if(!f || fwrite(maps[b.index],1,size,f)!=size || fclose(f)) die("NV12 output");
        }
        IO(fd,VIDIOC_QBUF,&b);
    }
    errors+=shutdown_isp();
    printf("frames=%u fps=%.3f min_us=%lld max_us=%lld gaps=%u errors=%u\n",
        n,last>first?(n-1)*1000000.0/(last-first):0.0,min,max,gaps,errors);
    return errors || gaps || !n || (count && n!=(unsigned)count);
}
