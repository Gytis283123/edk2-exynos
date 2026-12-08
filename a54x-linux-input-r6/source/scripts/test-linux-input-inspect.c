/* Synthetic decoder/identity tests; never evidence of a physical phone event. */
#define main inspect_program_main
#include "../edk2-exynos/tools/linux-init/linux-input-inspect.c"
#undef main
#include <assert.h>
static void sample(struct device *d,unsigned t,unsigned c,int value) {
 struct input_event e;memset(&e,0,sizeof(e));e.type=t;e.code=c;e.value=value;e.input_event_sec=123;e.input_event_usec=456;
 /* Deliberately split every native 24-byte event across reads. */
 process_bytes(d,&e,3);process_bytes(d,(const char *)&e+3,sizeof(e)-3);
}
static void frame(struct device *d) { sample(d,EV_SYN,SYN_REPORT,0); }
static void reset(struct device *d,unsigned mask) {
 unsigned i;memset(d,0,sizeof(*d));d->mask=mask;strcpy(d->event,"unit-test");
 for(i=0;i<4;i++){memset(&counts[i],0,sizeof(counts[i]));counts[i].state=-1;d->keypending[i]=-1;}
 d->mt=!!(mask&TOUCH);d->slotmax=15;d->x.maximum=d->y.maximum=4095;
}
static void setbit(unsigned char *p,unsigned n){p[n/8]|=(unsigned char)(1u<<(n%8));}
int main(int argc,char **argv) {
 struct device d;char path[PATH_MAX];unsigned i;
 assert(argc==3);runroot=argv[1];assert(open_log());
 assert(event_name("event1234")&&!event_name("event")&&!event_name("../event0")&&!event_name("event0evil"));
 reset(&d,UP|DOWN|POWER);
 sample(&d,EV_KEY,KEY_VOLUMEUP,1);assert(!counts[1].down);frame(&d);
 assert(counts[1].down==1&&!complete(1));
 sample(&d,EV_KEY,KEY_VOLUMEUP,1);frame(&d);assert(counts[1].duplicates==1);
 sample(&d,EV_KEY,KEY_VOLUMEUP,2);frame(&d);assert(counts[1].repeats==1);
 sample(&d,EV_KEY,KEY_VOLUMEUP,0);frame(&d);assert(complete(1)&&counts[1].cycles==1);
 sample(&d,EV_KEY,KEY_POWER,1);sample(&d,EV_SYN,SYN_DROPPED,0);frame(&d);
 assert(!counts[3].down&&!counts[3].up&&!counts[3].cycles&&counts[3].state==-1&&counts[3].lost==1);
 reset(&d,UP|DOWN|POWER);
 const unsigned codes[]={KEY_VOLUMEUP,KEY_VOLUMEDOWN,KEY_POWER};
 for(i=0;i<3;i++){sample(&d,EV_KEY,codes[i],1);frame(&d);sample(&d,EV_KEY,codes[i],0);frame(&d);assert(complete(i+1));}
 reset(&d,TOUCH);
 frame(&d);frame(&d);
 assert(counts[0].state==0&&!counts[0].down&&!counts[0].up&&!counts[0].cycles);
 sample(&d,EV_ABS,ABS_MT_TRACKING_ID,6);frame(&d);
 assert(!counts[0].down); /* A new session has no observed coordinates to retain. */
 sample(&d,EV_ABS,ABS_MT_TRACKING_ID,7);sample(&d,EV_ABS,ABS_MT_POSITION_X,0);sample(&d,EV_ABS,ABS_MT_POSITION_Y,4095);frame(&d);
 assert(counts[0].down==1&&!complete(0));
 sample(&d,EV_ABS,ABS_MT_POSITION_X,100);frame(&d);assert(counts[0].moves==1);
 sample(&d,EV_ABS,ABS_MT_SLOT,1);sample(&d,EV_ABS,ABS_MT_TRACKING_ID,8);
 sample(&d,EV_ABS,ABS_MT_POSITION_X,4095);sample(&d,EV_ABS,ABS_MT_POSITION_Y,0);frame(&d);
 assert(counts[0].contacts==2);
 sample(&d,EV_ABS,ABS_MT_SLOT,99);sample(&d,EV_ABS,ABS_MT_POSITION_X,9999);frame(&d);assert(counts[0].invalid==1);
 sample(&d,EV_ABS,ABS_MT_SLOT,0);sample(&d,EV_ABS,ABS_MT_TRACKING_ID,-1);frame(&d);
 sample(&d,EV_ABS,ABS_MT_SLOT,1);sample(&d,EV_ABS,ABS_MT_TRACKING_ID,-1);frame(&d);
 assert(complete(0)&&counts[0].cycles==1&&counts[0].up==1);
 sample(&d,EV_ABS,ABS_MT_SLOT,0);sample(&d,EV_ABS,ABS_MT_TRACKING_ID,9);
 frame(&d); /* Kernel elides unchanged X/Y for a same-position retouch. */
 assert(counts[0].down==2&&counts[0].state==1&&counts[0].moves==1);
 sample(&d,EV_ABS,ABS_MT_TRACKING_ID,-1);frame(&d);
 assert(counts[0].cycles==2&&counts[0].up==2);
 sample(&d,EV_ABS,ABS_MT_TRACKING_ID,10);
 sample(&d,EV_ABS,ABS_MT_POSITION_X,5000);sample(&d,EV_ABS,ABS_MT_POSITION_Y,10);frame(&d);
 assert(counts[0].down==2&&counts[0].invalid==2);
 sample(&d,EV_SYN,SYN_DROPPED,0);assert(counts[0].lost==1&&counts[0].state==-1);
 frame(&d);assert(counts[0].state==-1&&counts[0].up==2);
 d.drop=0; /* Simulated reopen: lost() discarded all previously known slots. */
 frame(&d);frame(&d);assert(counts[0].state==0&&counts[0].up==2&&counts[0].cycles==2);
 sample(&d,EV_ABS,ABS_MT_TRACKING_ID,11);frame(&d);
 assert(counts[0].down==2); /* Old coordinates cannot survive event loss. */
 unsigned char keys[BITS(KEY_MAX)]={0};setbit(keys,KEY_VOLUMEUP);setbit(keys,KEY_VOLUMEDOWN);setbit(keys,KEY_POWER);
 assert(join(path,sizeof(path),argv[2],"touch/5-004b/input/input1"));assert(source_mask(path,keys)==TOUCH);
 assert(join(path,sizeof(path),argv[2],"wrongtouch/5-004b/input/input1"));assert(!source_mask(path,keys));
 assert(join(path,sizeof(path),argv[2],"gpio/input/input2"));assert(source_mask(path,keys)==UP);
 assert(join(path,sizeof(path),argv[2],"pmic/keys/input/input3"));assert(source_mask(path,keys)==(DOWN|POWER));
 assert(join(path,sizeof(path),argv[2],"fake/keys/input/input3"));assert(!source_mask(path,keys));
 for(i=0;i<ND;i++)devices[i].fd=-1;
 summary();
 /* Force rotation with the real logger; retained old + current logs remain bounded. */
 logbytes=LOG_LIMIT;sample(&d,EV_SYN,SYN_REPORT,0);assert(!logerror);
 if(logfile)fclose(logfile);
 logfile=NULL;
 puts("PASS synthetic decoder: framed keys/repeats/duplicates, drop cancellation, split reads, touch move/release/MT/edges, same-position retouch, idle/reopen no invented release, invalid slots/ranges, exact DT/driver ancestry, bounded raw logs");
 return 0;
}
