#!/usr/bin/env python3
"""Exercise production slot/report functions with the kernel's real MT helpers."""
from pathlib import Path
import hashlib
import json
import os
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r5'
COMMON = OUT / 'driver-source/sec_common_fn.c'
MT = ROOT / 'kernel-a54x/Kernel.tar/Kernel/drivers/input/input-mt.c'


def function(source, name):
    match = re.search(r'^(?:static )?(?:void|bool|int) ' + re.escape(name) + r'\(', source, re.M)
    assert match, name
    start = match.start()
    brace = source.index('{', start)
    end, depth = brace + 1, 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


PREAMBLE = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <linux/input-event-codes.h>
typedef unsigned char u8;
#define A54X_RAMROOT_TOUCH 1
#define TRKID_MAX 0xffff
#define TRKID_SGN ((TRKID_MAX+1)>>1)
#define INPUT_MT_POINTER 1
#define INPUT_MT_DIRECT 2
#define INPUT_MT_DROP_UNUSED 4
#define INPUT_MT_SEMI_MT 16
#define MT_TOOL_FINGER 0
#define ABS_MT_FIRST ABS_MT_TOUCH_MAJOR
#define ABS_MT_LAST ABS_MT_TOOL_Y
#define SEC_TS_SUPPORT_TOUCH_COUNT 10
#define SEC_TS_COORDINATE_ACTION_RELEASE 0
#define SEC_TS_COORDINATE_ACTION_PRESS 1
#define SEC_TS_COORDINATE_ACTION_MOVE 2
#define SEC_TS_COORDINATE_ACTION_NONE 3
#define SEC_TS_COORDINATE_ACTION_FORCE_RELEASE 4
#define BTN_PALM 0x118
#define BTN_LARGE_PALM 0x119
#define KEY_INT_CANCEL 0x1c0
#define ABS_MT_CUSTOM 0x3e
#define input_err(a,d,...) ((void)(d))
#define input_info(a,d,...) ((void)(d))
#define input_dbg(a,d,...) ((void)(d))
#define IS_ERR_OR_NULL(p) 0
struct input_mt_slot { int abs[ABS_MT_LAST-ABS_MT_FIRST+1]; unsigned int frame; };
struct input_mt { int trkid,num_slots,slot; unsigned int flags,frame; struct input_mt_slot slots[10]; };
struct input_dev { struct input_mt *mt; uint64_t absbit[2]; int abs[ABS_CNT], key[KEY_CNT]; };
struct coord { int action,x,y,z,major,minor,p_x,p_y,mcount,palm_count,noise_level,max_strength,hover_id_num,ttype,id; };
struct sec_ts_plat_data {
 struct input_dev *input_dev,*input_dev_proximity;
 struct coord coord[10],prev_coord[10];
 bool support_mt_pressure,fill_slot,prox_power_off;
 unsigned int palm_flag; int touch_count,print_info_cnt_release;
 struct {int check_multi,multi_count,all_finger_count;} hw_param;
 struct {struct {void (*func)(void);int entry;} work;} interrupt_notify_work;
};
struct device {struct sec_ts_plat_data *platform_data;};
static unsigned int frames,legacy_x_events,legacy_y_events,reported;
static int test_bit(unsigned int bit,const uint64_t *bits) {return (bits[bit/64]>>(bit%64))&1;}
static int input_mt_get_value(const struct input_mt_slot *s,unsigned int code) {return s->abs[code-ABS_MT_FIRST];}
static void input_mt_set_value(struct input_mt_slot *s,unsigned int code,int val) {s->abs[code-ABS_MT_FIRST]=val;}
static bool input_mt_is_used(const struct input_mt *mt,const struct input_mt_slot *s) {return mt->frame==s->frame;}
static int input_mt_new_trkid(struct input_mt *mt) {return mt->trkid++ & TRKID_MAX;}
static int input_abs_get_val(struct input_dev *d,unsigned int c) {return d->abs[c];}
static void input_event(struct input_dev *d,unsigned int type,unsigned int code,int value) {
 assert(d); reported++;
 if(type==EV_ABS) {
  if(code==ABS_MT_SLOT) {assert(value>=0&&value<d->mt->num_slots);d->mt->slot=value;}
  else if(code>=ABS_MT_FIRST&&code<=ABS_MT_LAST) input_mt_set_value(&d->mt->slots[d->mt->slot],code,value);
  else {assert(code<ABS_CNT);d->abs[code]=value;legacy_x_events+=(code==ABS_X);legacy_y_events+=(code==ABS_Y);}
 } else if(type==EV_KEY) {assert(code<KEY_CNT);d->key[code]=value;}
}
static void input_mt_slot(struct input_dev *d,int slot) {input_event(d,EV_ABS,ABS_MT_SLOT,slot);}
static void input_report_key(struct input_dev *d,unsigned int c,int v) {input_event(d,EV_KEY,c,v);}
static void input_report_abs(struct input_dev *d,unsigned int c,int v) {input_event(d,EV_ABS,c,v);}
static void input_sync(struct input_dev *d) {(void)d;frames++;}
static int list_empty(int *p) {(void)p;return 1;}
static void schedule_work(void *p) {(void)p;}
static void sec_input_coord_log(struct device *d,u8 id,int action) {(void)d;(void)id;(void)action;}
'''

TESTS = r'''
static struct input_dev input;
static struct input_mt mt;
static struct sec_ts_plat_data platform;
static struct device device={&platform};
static void prepare(void) {
 memset(&input,0,sizeof(input));memset(&mt,0,sizeof(mt));memset(&platform,0,sizeof(platform));
 input.mt=&mt;mt.num_slots=10;mt.flags=INPUT_MT_DIRECT;mt.frame=1;platform.input_dev=&input;platform.support_mt_pressure=true;
 input.absbit[ABS_MT_PRESSURE/64]|=UINT64_C(1)<<(ABS_MT_PRESSURE%64);
 for(int i=0;i<10;i++) {input_mt_set_value(&mt.slots[i],ABS_MT_TRACKING_ID,-1);platform.coord[i].action=platform.prev_coord[i].action=SEC_TS_COORDINATE_ACTION_NONE;}
 frames=legacy_x_events=legacy_y_events=reported=0;
}
static void hardware_contact(int slot,int action,int x,int y) {
 platform.prev_coord[slot]=platform.coord[slot];platform.coord[slot].action=action;
 platform.coord[slot].x=x;platform.coord[slot].y=y;platform.coord[slot].z=50;platform.coord[slot].major=9;platform.coord[slot].minor=7;
 sec_input_coord_event_fill_slot(&device,slot);
}
static void frame(void) {sec_input_coord_event_sync_slot(&device);}
int main(void) {
 unsigned int old_frames,old_reported;
 prepare();frame();assert(!frames&&!reported&&!legacy_x_events); /* no hardware frame -> no invented output */
 hardware_contact(0,SEC_TS_COORDINATE_ACTION_PRESS,100,200);frame();
 assert(frames==1&&input.abs[ABS_X]==100&&input.abs[ABS_Y]==200&&input.key[BTN_TOUCH]==1);
 assert(input_mt_get_value(&mt.slots[0],ABS_MT_TRACKING_ID)==0&&platform.touch_count==1);
 hardware_contact(0,SEC_TS_COORDINATE_ACTION_MOVE,140,250);frame();
 assert(frames==2&&input.abs[ABS_X]==140&&input.abs[ABS_Y]==250&&legacy_x_events==2&&legacy_y_events==2);
 hardware_contact(1,SEC_TS_COORDINATE_ACTION_PRESS,900,1200);frame();
 assert(platform.touch_count==2&&input.abs[ABS_X]==140&&input_mt_get_value(&mt.slots[1],ABS_MT_TRACKING_ID)==1);
 hardware_contact(1,SEC_TS_COORDINATE_ACTION_MOVE,4095,0);frame();
 assert(input_mt_get_value(&mt.slots[1],ABS_MT_POSITION_X)==4095&&input.abs[ABS_X]==140); /* oldest real contact */
 hardware_contact(0,SEC_TS_COORDINATE_ACTION_RELEASE,140,250);frame();
 assert(platform.touch_count==1&&input.key[BTN_TOUCH]==1&&input.abs[ABS_X]==4095&&input.abs[ABS_Y]==0);
 hardware_contact(1,SEC_TS_COORDINATE_ACTION_RELEASE,4095,0);frame();
 assert(!platform.touch_count&&!input.key[BTN_TOUCH]&&input.abs[ABS_PRESSURE]==0);
 assert(input_mt_get_value(&mt.slots[0],ABS_MT_TRACKING_ID)==-1&&input_mt_get_value(&mt.slots[1],ABS_MT_TRACKING_ID)==-1);
 old_frames=frames;old_reported=reported;frame();assert(frames==old_frames&&reported==old_reported);
 hardware_contact(0,SEC_TS_COORDINATE_ACTION_RELEASE,0,0);frame();assert(frames==old_frames); /* duplicate release rejected */
 hardware_contact(2,SEC_TS_COORDINATE_ACTION_PRESS,0,4095);frame();assert(input.abs[ABS_X]==0&&input.abs[ABS_Y]==4095);
 sec_input_release_all_finger(&device);assert(frames==old_frames+2&&!input.key[BTN_TOUCH]&&!platform.touch_count);
 for(int i=0;i<10;i++) assert(input_mt_get_value(&mt.slots[i],ABS_MT_TRACKING_ID)==-1);
 prepare();
 for(int pass=0;pass<100;pass++) {
  hardware_contact(0,SEC_TS_COORDINATE_ACTION_PRESS,pass,pass*2);frame();
  for(int step=1;step<=20;step++) {
   hardware_contact(0,SEC_TS_COORDINATE_ACTION_MOVE,pass+step,pass*2+step);frame();
   assert(input.abs[ABS_X]==pass+step&&input.abs[ABS_Y]==pass*2+step&&platform.touch_count==1);
  }
  hardware_contact(0,SEC_TS_COORDINATE_ACTION_RELEASE,pass+20,pass*2+20);frame();
  assert(!input.key[BTN_TOUCH]&&!platform.touch_count);
 }
 assert(frames==2200);
 puts("PASS actual RAM Linux slot fill/report/sync/release and kernel MT helpers: press/move/multitouch/edges/release, oldest-contact legacy axes, no idle/duplicate-release frames");
 return 0;
}
'''


def main():
    common, mt = COMMON.read_text(), MT.read_text()
    functions = '\n'.join(function(mt, name) for name in (
        'input_mt_report_slot_state', 'input_mt_report_finger_count',
        'input_mt_report_pointer_emulation', '__input_mt_drop_unused', 'input_mt_sync_frame'))
    functions += '\n' + '\n'.join(function(common, name) for name in (
        'sec_input_coord_report', 'sec_input_coord_event_fill_slot',
        'sec_input_coord_event_sync_slot', 'sec_input_release_all_finger'))
    baseline = (ROOT / 'out-v1382-linux/driver-source/sec_common_fn.c').read_text()
    for name in ('sec_input_coord_event_sync_slot', 'sec_input_release_all_finger'):
        def tokens(code):
            return ''.join(subprocess.check_output(['gcc', '-E', '-P', '-x', 'c', '-'], input=code, text=True).split())
        previous = function(baseline, name)
        if name == 'sec_input_coord_event_sync_slot':
            # The condition now needs a compound statement for the RAM branch.
            previous = previous.replace('\tif (pdata->fill_slot)\n\t\tinput_sync(pdata->input_dev);',
                                        '\tif (pdata->fill_slot) {\n\t\tinput_sync(pdata->input_dev);\n\t}')
        assert tokens(function(common, name)) == tokens(previous), 'Stock branch changed: ' + name
    with tempfile.TemporaryDirectory(prefix='a54x-real-slots-') as temporary:
        path = Path(temporary)
        source = path / 'test.c'; source.write_text(PREAMBLE + functions + TESTS)
        binary = path / ('test.exe' if os.name == 'nt' else 'test')
        flags = ['-std=c11', '-O1', '-g', '-Wall', '-Wextra', '-Werror', '-Wno-unused-parameter']
        if os.name == 'posix': flags += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        subprocess.run(['gcc', *flags, '-I' + str(ROOT / 'kernel-a54x/Kernel.tar/Kernel/include/uapi'),
                        str(source), '-o', str(binary)], check=True)
        subprocess.run([str(binary)], check=True)
    report = {'passed': True, 'production_functions_executed': True, 'kernel_mt_helpers_executed': True,
              'stock_branch_unchanged': True, 'no_idle_or_duplicate_release_frames': True,
              'press_move_multitouch_release_and_edges': True, 'physical_phone_tested': False,
              'repeated_taps': 100, 'moves_per_tap': 20, 'asan_ubsan': os.name == 'posix',
              'source_sha256': hashlib.sha256(COMMON.read_bytes()).hexdigest(),
              'kernel_mt_sha256': hashlib.sha256(MT.read_bytes()).hexdigest()}
    (OUT / 'touch-legacy-axis-tests.json').write_text(json.dumps(report, indent=2) + '\n')


if __name__ == '__main__':
    main()
