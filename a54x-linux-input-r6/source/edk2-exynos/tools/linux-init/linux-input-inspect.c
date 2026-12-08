/* A546B read-only evdev capture. Never grabs/injects events or handles shutdown.
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 */
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#define ND 16
#define NS 64
#define LOG_LIMIT (256 * 1024)
#define TOUCH 1u
#define UP 2u
#define DOWN 4u
#define POWER 8u
#define BITS(n) (((n)+8u)/8u)
struct evidence { uint64_t down, up, cycles, repeats, duplicates, frames, moves, lost, invalid; int state, pending, contacts; };
struct finger { int active,id,x,y,hx,hy,oldactive,oldid,oldx,oldy; };
struct device {
 int fd,slot,slotmin,slotmax,mt,legacy,drop,keypending[4]; unsigned mask;
 char event[32],name[256],ancestry[PATH_MAX];
 unsigned char keys[BITS(KEY_MAX)],axes[BITS(ABS_MAX)],pending[sizeof(struct input_event)];
 struct input_absinfo x,y; struct finger fingers[NS]; size_t used;
};
static struct evidence counts[4];
static struct device devices[ND];
static const unsigned masks[]={TOUCH,UP,DOWN,POWER};
static const char *names[]={"Touch","VolUp","VolDown","Power"};
static const char *sysroot="/sys",*devroot="/dev/input",*runroot="/run";
static FILE *logfile; static size_t logbytes; static int logerror;
static volatile sig_atomic_t stopping;
static int join(char *out,size_t capacity,const char *a,const char *b) {
 int n=snprintf(out,capacity,"%s/%s",a,b); return n>=0&&(size_t)n<capacity;
}
static const char *base(const char *p) { const char *s=strrchr(p,'/'); return s?s+1:p; }
static int bit(const unsigned char *p,unsigned n) { return (p[n/8]>>(n%8))&1; }
static int event_name(const char *p) {
 if(strncmp(p,"event",5)||!p[5]||strlen(p)>=sizeof(devices[0].event))return 0;
 for(p+=5;*p;p++)if(*p<'0'||*p>'9')return 0;
 return 1;
}
static uint64_t now_ms(void) {
 struct timespec t; if(clock_gettime(CLOCK_MONOTONIC,&t))return 0;
 return (uint64_t)t.tv_sec*1000+(uint64_t)t.tv_nsec/1000000;
}
static void quote(FILE *f,const char *s) {
 const unsigned char *p=(const unsigned char *)s; fputc('"',f);
 for(;*p;p++) {
  if(*p=='"'||*p=='\\'){fputc('\\',f);fputc(*p,f);}
  else if(*p<32||*p>126)fprintf(f,"\\u%04x",*p);else fputc(*p,f);
 } fputc('"',f);
}
static int compatible(const char *directory,const char *wanted) {
 char path[PATH_MAX],buf[4096]; size_t n,i=0,len=strlen(wanted); FILE *f;
 if(!join(path,sizeof(path),directory,"of_node/compatible")||!(f=fopen(path,"rb")))return 0;
 n=fread(buf,1,sizeof(buf),f);fclose(f);
 while(i<n) { size_t k=strnlen(buf+i,n-i);if(k==n-i)return 0;
  if(k==len&&!memcmp(buf+i,wanted,k))return 1;
  i+=k+1; } return 0;
}
static int driver_is(const char *directory,const char *wanted) {
 char path[PATH_MAX],resolved[PATH_MAX];
 return join(path,sizeof(path),directory,"driver")&&realpath(path,resolved)&&!strcmp(base(resolved),wanted);
}
/* Actual ancestry plus bound driver; product strings/capabilities alone are insufficient. */
static unsigned source_mask(const char *resolved,const unsigned char *keys) {
 char path[PATH_MAX];int depth,pmic=0,keydriver=0;unsigned mask=0;
 if(strlen(resolved)>=sizeof(path))return 0;
 strcpy(path,resolved);
 for(depth=0;depth<24&&path[0];depth++) {
  const char *name=base(path);size_t n=strlen(name);
  if(n>5&&!strcmp(name+n-5,"-004b")&&compatible(path,"synaptics,synaptics_ts")&&driver_is(path,"synaptics_ts"))mask|=TOUCH;
  if(compatible(path,"gpio-keys")&&driver_is(path,"gpio-keys")&&bit(keys,KEY_VOLUMEUP))mask|=UP;
  if(compatible(path,"samsung,s2mpu15mfd"))pmic=1;
  if(driver_is(path,"s2mpu15-power-keys"))keydriver=1;
  char *slash=strrchr(path,'/');if(!slash||slash==path)break;*slash=0;
 }
 if(pmic&&keydriver) { if(bit(keys,KEY_VOLUMEDOWN))mask|=DOWN;if(bit(keys,KEY_POWER))mask|=POWER; }
 return mask;
}
static int open_log(void) {
 char path[PATH_MAX];struct stat s;
 if(!join(path,sizeof(path),runroot,"input-events.jsonl")||!(logfile=fopen(path,"ab")))return 0;
 logbytes=!fstat(fileno(logfile),&s)&&s.st_size>0?(size_t)s.st_size:0;return 1;
}
static int log_ready(void) {
 char path[PATH_MAX],old[PATH_MAX];
 if(!logfile)return 0;
 if(logbytes>=LOG_LIMIT) {
  fclose(logfile);logfile=NULL;
  if(!join(path,sizeof(path),runroot,"input-events.jsonl")||!join(old,sizeof(old),runroot,"input-events.previous.jsonl")||
     rename(path,old)||!open_log()) {logerror=1;return 0;}
 }return 1;
}
static void log_done(void) {
 long n;if(fflush(logfile)||(n=ftell(logfile))<0)logerror=1;else logbytes=(size_t)n;
}
static const char *label(unsigned t,unsigned c) {
 if(t==EV_SYN&&c==SYN_REPORT)return "SYN_REPORT";
 if(t==EV_SYN&&c==SYN_DROPPED)return "SYN_DROPPED";
 if(t==EV_KEY&&c==KEY_VOLUMEUP)return "KEY_VOLUMEUP";
 if(t==EV_KEY&&c==KEY_VOLUMEDOWN)return "KEY_VOLUMEDOWN";
 if(t==EV_KEY&&c==KEY_POWER)return "KEY_POWER";
 if(t==EV_KEY&&c==BTN_TOUCH)return "BTN_TOUCH";
 if(t==EV_ABS&&c==ABS_X)return "ABS_X";
 if(t==EV_ABS&&c==ABS_Y)return "ABS_Y";
 if(t==EV_ABS&&c==ABS_MT_SLOT)return "ABS_MT_SLOT";
 if(t==EV_ABS&&c==ABS_MT_TRACKING_ID)return "ABS_MT_TRACKING_ID";
 if(t==EV_ABS&&c==ABS_MT_POSITION_X)return "ABS_MT_POSITION_X";
 if(t==EV_ABS&&c==ABS_MT_POSITION_Y)return "ABS_MT_POSITION_Y";
 return "OTHER";
}
static void raw_event(const struct device *d,const struct input_event *e) {
 if(!log_ready())return;
 fprintf(logfile,"{\"record\":\"event\",\"event\":");quote(logfile,d->event);
 fprintf(logfile,",\"sec\":%lld,\"usec\":%lld,\"type\":%u,\"code\":%u,\"name\":",
  (long long)e->input_event_sec,(long long)e->input_event_usec,e->type,e->code);
 quote(logfile,label(e->type,e->code));fprintf(logfile,",\"value\":%d}\n",e->value);log_done();
}
static void lost(struct device *d) {
 unsigned i;for(i=0;i<4;i++)if(d->mask&masks[i]) { counts[i].state=-1;counts[i].pending=0;counts[i].lost++; }
 memset(d->fingers,0,sizeof(d->fingers));d->legacy=0;
 for(i=0;i<4;i++)d->keypending[i]=-1;
}
static void transition(struct evidence *c,int down) {
 if(c->state==down){c->duplicates++;return;}c->state=down;
 if(down){c->down++;c->pending=1;}else{c->up++;if(c->pending)c->cycles++;c->pending=0;}
}
static void process_event(struct device *d,const struct input_event *e) {
 unsigned i;static const unsigned codes[]={0,KEY_VOLUMEUP,KEY_VOLUMEDOWN,KEY_POWER};
 raw_event(d,e);
 if(e->type==EV_SYN&&e->code==SYN_DROPPED){lost(d);d->drop=1;return;}
 if(d->drop)return;
 if(e->type==EV_SYN&&e->code==SYN_REPORT)for(i=1;i<4;i++)if(d->mask&masks[i]) {
  counts[i].frames++;
  if(d->keypending[i]>=0)transition(&counts[i],d->keypending[i]);
  d->keypending[i]=-1;
 }
 if(e->type==EV_KEY)for(i=1;i<4;i++)if((d->mask&masks[i])&&e->code==codes[i]) {
  if(e->value==2)counts[i].repeats++;else if(e->value==0||e->value==1)d->keypending[i]=e->value;else counts[i].invalid++;
 }
 if(!(d->mask&TOUCH))return;
 if(e->type==EV_ABS&&e->code==ABS_MT_SLOT) {
  if(e->value<d->slotmin||e->value>d->slotmax){d->slot=-1;counts[0].invalid++;}else d->slot=e->value-d->slotmin;
 }else if(e->type==EV_ABS&&d->slot>=0&&d->slot<NS) {
  struct finger *f=&d->fingers[d->slot];
  if(e->code==ABS_MT_TRACKING_ID){
   if(e->value < -1)counts[0].invalid++;
   /* Evdev retains each slot's coordinates when a new tracking ID arrives.
    * Unchanged positions may be elided. Keep only positions observed during
    * this open session; lost()/initialize() clear them before recovery. */
   else {f->active=e->value>=0;f->id=e->value;}
  }
  if(e->code==(d->mt?ABS_MT_POSITION_X:ABS_X)){
   if(e->value<d->x.minimum||e->value>d->x.maximum){counts[0].invalid++;f->hx=0;}else {f->x=e->value;f->hx=1;}
  }
  if(e->code==(d->mt?ABS_MT_POSITION_Y:ABS_Y)){
   if(e->value<d->y.minimum||e->value>d->y.maximum){counts[0].invalid++;f->hy=0;}else {f->y=e->value;f->hy=1;}
  }
 }else if(!d->mt&&e->type==EV_KEY&&e->code==BTN_TOUCH)d->legacy=e->value!=0;
 if(e->type==EV_SYN&&e->code==SYN_REPORT) {
  int contacts=0,moved=0;
  for(i=0;i<NS;i++){
   struct finger *f=&d->fingers[i];int active=(d->mt?f->active:(i==0&&d->legacy))&&f->hx&&f->hy;
   if(active){contacts++;if(f->oldactive&&f->id==f->oldid&&f->hx&&f->hy&&(f->x!=f->oldx||f->y!=f->oldy))moved=1;}
   f->oldactive=active;f->oldid=f->id;f->oldx=f->x;f->oldy=f->y;
  }
  counts[0].frames++;if(contacts>counts[0].contacts)counts[0].contacts=contacts;if(moved)counts[0].moves++;
  /* An idle SYN_REPORT establishes neutral state, not a release event.
   * This also applies after SYN_DROPPED/reopen, where prior state is unknown. */
  if(!contacts&&counts[0].state<0)counts[0].state=0;
  else if((contacts>0)!=counts[0].state)transition(&counts[0],contacts>0);
 }
}
static void process_bytes(struct device *d,const void *buffer,size_t n) {
 const unsigned char *p=buffer;
 while(n){size_t k=sizeof(d->pending)-d->used;struct input_event e;if(k>n)k=n;
  memcpy(d->pending+d->used,p,k);d->used+=k;p+=k;n-=k;
  if(d->used==sizeof(d->pending)){memcpy(&e,d->pending,sizeof(e));d->used=0;process_event(d,&e);}
 }
}
static int initialize(struct device *d,const char *name) {
 char path[PATH_MAX],relative[80];struct input_absinfo slots;
 memset(d,0,sizeof(*d));d->fd=-1;
 for(unsigned i=0;i<4;i++)d->keypending[i]=-1;
 if(!event_name(name))return 0;
 snprintf(relative,sizeof(relative),"class/input/%.31s/device",name);
 if(!join(path,sizeof(path),sysroot,relative)||!realpath(path,d->ancestry)||!join(path,sizeof(path),devroot,name))return 0;
 int fd=open(path,O_RDONLY|O_NONBLOCK|O_CLOEXEC);if(fd<0)return 0;
 if(ioctl(fd,EVIOCGBIT(EV_KEY,sizeof(d->keys)),d->keys)<0){close(fd);return 0;}
 d->mask=source_mask(d->ancestry,d->keys);if(!d->mask){close(fd);return 0;}
 ioctl(fd,EVIOCGNAME(sizeof(d->name)),d->name);d->name[sizeof(d->name)-1]=0;
 if(d->mask&TOUCH){
  if(ioctl(fd,EVIOCGBIT(EV_ABS,sizeof(d->axes)),d->axes)<0){close(fd);return 0;}
  d->mt=bit(d->axes,ABS_MT_TRACKING_ID)&&bit(d->axes,ABS_MT_POSITION_X)&&bit(d->axes,ABS_MT_POSITION_Y);
  if(d->mt){
   if(!bit(d->axes,ABS_MT_SLOT)||ioctl(fd,EVIOCGABS(ABS_MT_SLOT),&slots)<0||slots.minimum<0||
      slots.maximum<slots.minimum||slots.maximum-slots.minimum>=NS||
      ioctl(fd,EVIOCGABS(ABS_MT_POSITION_X),&d->x)<0||ioctl(fd,EVIOCGABS(ABS_MT_POSITION_Y),&d->y)<0||
      d->x.maximum<=d->x.minimum||d->y.maximum<=d->y.minimum){close(fd);return 0;}
   d->slotmin=slots.minimum;d->slotmax=slots.maximum;
  }else if(!bit(d->keys,BTN_TOUCH)||!bit(d->axes,ABS_X)||!bit(d->axes,ABS_Y)||
    ioctl(fd,EVIOCGABS(ABS_X),&d->x)<0||ioctl(fd,EVIOCGABS(ABS_Y),&d->y)<0||
    d->x.maximum<=d->x.minimum||d->y.maximum<=d->y.minimum){close(fd);return 0;}
 }
 strcpy(d->event,name);d->fd=fd;
 if(log_ready()){
  fprintf(logfile,"{\"record\":\"device\",\"monotonic_ms\":%llu,\"event\":",(unsigned long long)now_ms());quote(logfile,name);
  fprintf(logfile,",\"name\":");quote(logfile,d->name);fprintf(logfile,",\"ancestry\":");quote(logfile,d->ancestry);
  fprintf(logfile,",\"source_mask\":%u}\n",d->mask);log_done();
 }return 1;
}
static void discover(void) {
 char path[PATH_MAX];DIR *directory;struct dirent *entry;
 if(!join(path,sizeof(path),sysroot,"class/input")||!(directory=opendir(path)))return;
 while((entry=readdir(directory))){
  int i,free_index=-1,exists=0;if(!event_name(entry->d_name))continue;
  for(i=0;i<ND;i++){if(devices[i].fd>=0&&!strcmp(devices[i].event,entry->d_name))exists=1;if(devices[i].fd<0&&free_index<0)free_index=i;}
  if(!exists&&free_index>=0)initialize(&devices[free_index],entry->d_name);
 }closedir(directory);
}
static int complete(unsigned i) { return counts[i].cycles&&counts[i].frames&&(i||counts[0].moves); }
static const char *observed(unsigned i) { return complete(i)?"EVENT_SEQUENCE_OBSERVED":counts[i].down?"PRESS_OBSERVED":"NOT_TESTED"; }
static int finish(FILE *f,const char *temporary,const char *target) {
 int failed=ferror(f);if(fclose(f))failed=1;return !failed&&!rename(temporary,target);
}
static void summary(void) {
 char temporary[PATH_MAX],target[PATH_MAX];unsigned present=0,i;FILE *f;
 for(i=0;i<ND;i++)if(devices[i].fd>=0)present|=devices[i].mask;
 if(!join(temporary,sizeof(temporary),runroot,".input-report.json.next")||
    !join(target,sizeof(target),runroot,"input-report.json")||!(f=fopen(temporary,"wb")))return;
 fprintf(f,"{\"version\":1,\"monotonic_ms\":%llu,\"physical_verified\":false,\"read_only_evdev\":true,\"log_error\":%s,\"components\":[",
   (unsigned long long)now_ms(),logerror?"true":"false");
 for(i=0;i<4;i++){
  struct evidence *c=&counts[i];if(i)fputc(',',f);fprintf(f,"{\"component\":");quote(f,names[i]);
  fprintf(f,",\"detected\":%s,\"event_evidence\":\"%s\",\"state\":%d,\"presses\":%llu,\"releases\":%llu,\"cycles\":%llu,\"repeats\":%llu,\"duplicates\":%llu,\"frames\":%llu,\"movement_frames\":%llu,\"maximum_contacts\":%d,\"losses\":%llu,\"invalid_events\":%llu}",
   present&masks[i]?"true":"false",observed(i),c->state,(unsigned long long)c->down,(unsigned long long)c->up,
   (unsigned long long)c->cycles,(unsigned long long)c->repeats,(unsigned long long)c->duplicates,
   (unsigned long long)c->frames,(unsigned long long)c->moves,c->contacts,(unsigned long long)c->lost,(unsigned long long)c->invalid);
 }
 fprintf(f,"],\"devices\":[");int first=1;
 for(i=0;i<ND;i++)if(devices[i].fd>=0){
  struct device *d=&devices[i];if(!first)fputc(',',f);first=0;
  fprintf(f,"{\"event\":");quote(f,d->event);fprintf(f,",\"name\":");quote(f,d->name);fprintf(f,",\"ancestry\":");quote(f,d->ancestry);
  fprintf(f,",\"source_mask\":%u,\"ABS_X\":%s,\"ABS_Y\":%s,\"BTN_TOUCH\":%s,\"ABS_MT_TRACKING_ID\":%s,\"ABS_MT_SLOT\":%s,\"x_min\":%d,\"x_max\":%d,\"y_min\":%d,\"y_max\":%d}",
   d->mask,bit(d->axes,ABS_X)?"true":"false",bit(d->axes,ABS_Y)?"true":"false",bit(d->keys,BTN_TOUCH)?"true":"false",
   bit(d->axes,ABS_MT_TRACKING_ID)?"true":"false",bit(d->axes,ABS_MT_SLOT)?"true":"false",d->x.minimum,d->x.maximum,d->y.minimum,d->y.maximum);
 }
 fprintf(f,"]}\n");finish(f,temporary,target);
 if(!join(temporary,sizeof(temporary),runroot,".input-summary.next")||
    !join(target,sizeof(target),runroot,"input-summary")||!(f=fopen(temporary,"wb")))return;
 for(i=0;i<4;i++){
  char line[128];const char *status=complete(i)?"events observed":"NOT TESTED";
  snprintf(line,sizeof(line),"%s %s %s %llu/%llu",names[i],present&masks[i]?"bound":"absent",status,
    (unsigned long long)counts[i].down,(unsigned long long)counts[i].up);
  fprintf(f,"%.53s\n",line);
 }finish(f,temporary,target);
}
static void stop(int n) { (void)n;stopping=1; }
static void usage(FILE *f) {
 fprintf(f,"input-inspect [--sys /sys] [--dev /dev/input] [--run /run] [--seconds N] [--once]\n"
  "Read-only A546B evdev capture; rescan after modules. No grabs or power actions.\n"
  "Writes input-summary (4 rows), input-report.json, bounded input-events*.jsonl.\n");
}
int main(int argc,char **argv) {
 uint64_t deadline=0,nextscan=0,nextsummary=0;int once=0,i;
 for(i=1;i<argc;i++){
  if(!strcmp(argv[i],"--help")){usage(stdout);return 0;}
  if(!strcmp(argv[i],"--once")){once=1;continue;}
  if(i+1>=argc){usage(stderr);return 2;}
  if(!strcmp(argv[i],"--sys"))sysroot=argv[++i];else if(!strcmp(argv[i],"--dev"))devroot=argv[++i];
  else if(!strcmp(argv[i],"--run"))runroot=argv[++i];
  else if(!strcmp(argv[i],"--seconds")){
   char *end;errno=0;unsigned long n=strtoul(argv[++i],&end,10);
   if(errno||!*argv[i]||*end||!n||n>86400){usage(stderr);return 2;}deadline=now_ms()+n*1000;
  }else{usage(stderr);return 2;}
 }
 if(mkdir(runroot,0755)&&errno!=EEXIST){perror(runroot);return 1;}if(!open_log()){perror("input-events.jsonl");return 1;}
 for(i=0;i<ND;i++)devices[i].fd=-1;
 for(i=0;i<4;i++)counts[i].state=-1;
 signal(SIGTERM,stop);signal(SIGINT,stop);
 while(!stopping){
  struct pollfd fds[ND];uint64_t now=now_ms();
  if(now>=nextscan){discover();nextscan=now+1000;}if(now>=nextsummary||once){summary();nextsummary=now+250;}
  if(once||(deadline&&now>=deadline))break;
  for(i=0;i<ND;i++){fds[i].fd=devices[i].fd;fds[i].events=POLLIN;fds[i].revents=0;}
  if(poll(fds,ND,100)<0&&errno!=EINTR){perror("poll");logerror=1;break;}
  for(i=0;i<ND;i++)if(fds[i].revents){
   struct device *d=&devices[i];if(fds[i].revents&POLLIN){
    unsigned char b[sizeof(struct input_event)*64];ssize_t n=read(d->fd,b,sizeof(b));
    if(n>0)process_bytes(d,b,(size_t)n);else if(!n||(errno!=EAGAIN&&errno!=EINTR)){lost(d);d->drop=1;}
   }
   if((fds[i].revents&(POLLERR|POLLHUP|POLLNVAL))||d->drop){if(!d->drop)lost(d);close(d->fd);d->fd=-1;}
  }
 }
 summary();for(i=0;i<ND;i++)if(devices[i].fd>=0)close(devices[i].fd);if(logfile)fclose(logfile);return logerror?1:0;
}
