#!/usr/bin/env python3
"""Exercise actual vendor IRQ callbacks against a small Linux-input mock."""
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r5'


def function(source, name):
    match = re.search(r'static\s+(?:void|int|irqreturn_t)\s+' + name + r'\([^;{}]*\)\s*\{', source)
    assert match, name
    brace = source.index('{', match.start())
    end, depth = brace + 1, 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[match.start():end]


PRELUDE = r'''
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#define HZ 1000
#define WAKELOCK_TIME (HZ/10)
#define EV_KEY 1
#define IRQ_HANDLED 1
typedef int irqreturn_t;
#define pr_err(...) do {} while (0)
struct wakeup_source { int unused; };
struct device { struct { struct wakeup_source *wakeup; } power; };
struct input_dev { void *data; struct { struct device *parent; } dev; };
struct pmic_keys_button { unsigned int type, code; bool wakeup; };
struct pmic_button_data {
 struct pmic_keys_button *button;
 struct input_dev *input;
 void *irq_wqueue;
 int key_work;
 bool key_pressed, suspended;
 int irq_key_p, irq_key_r;
};
struct platform_data { int nbuttons; };
struct s2mpu15_keys_drvdata {
 struct device *dev; struct platform_data *pdata;
 struct pmic_button_data button_data[2];
};
static struct s2mpu15_keys_drvdata data;
static int states[256], log_code[512], log_value[512], used, raw_press, sync_calls;
static int pending[2], stay_calls, relax_calls, wake_active;
static void *input_get_drvdata(struct input_dev *input) { return input->data; }
static unsigned int jiffies_to_msecs(long t) { return (unsigned int)t; }
static void __pm_wakeup_event(struct wakeup_source *ws, unsigned int ms) { assert(ws && ms == 100); }
static void pm_stay_awake(struct device *dev) { assert(dev); stay_calls++; wake_active = 1; }
#ifdef A54X_RAMROOT_INPUT
static void pm_relax(struct device *dev) { assert(dev); relax_calls++; wake_active = 0; }
#endif
/* Linux input core filters unchanged EV_KEY values. */
static void input_event(struct input_dev *input, unsigned int type, unsigned int code, int value)
{
 assert(input && type == EV_KEY && code < 256 && (value == 0 || value == 1));
 if (value) raw_press++;
 if (states[code] == value) return;
 assert(used < 512); states[code] = value;
 log_code[used] = (int)code; log_value[used++] = value;
}
static void input_sync(struct input_dev *input) { assert(input); sync_calls++; }
#ifndef A54X_RAMROOT_INPUT
static void input_report_key(struct input_dev *input, unsigned int code, int value)
{ input_event(input, EV_KEY, code, value); }
#endif
static int queue_delayed_work(void *queue, int *work, int delay)
{
 int i; (void)queue; assert(delay == 0);
 for (i = 0; i < 2; i++) if (work == &data.button_data[i].key_work) {
  if (pending[i]) return 0;
  pending[i] = 1; return 1;
 }
 assert(0); return 0;
}
'''

MAIN = r'''
static void flush_work(void)
{
 int i;
 for (i = 0; i < 2; i++) if (pending[i]) {
  pending[i] = 0;
#ifdef A54X_RAMROOT_INPUT
  s2mpu15_keys_power_report_event(&data.button_data[i], data.button_data[i].key_pressed);
#else
  s2mpu15_keys_power_report_event(&data.button_data[i]);
#endif
 }
}
int main(void)
{
 static struct wakeup_source ws = {0};
 struct device dev = {{&ws}};
 struct input_dev input = {&data, {&dev}};
 static struct pmic_keys_button buttons[2] = {{EV_KEY,116,true},{EV_KEY,114,false}};
 static struct platform_data pdata = {2};
 int i;
 data.dev = &dev; data.pdata = &pdata;
 for (i = 0; i < 2; i++) {
  data.button_data[i].button = &buttons[i]; data.button_data[i].input = &input;
  data.button_data[i].irq_key_p = 10 + i * 2;
  data.button_data[i].irq_key_r = 11 + i * 2;
 }
 /* Parent PMIC can report both physical edges before queued work runs. */
 assert(s2mpu15_keys_press_irq_handler(10,&data) == IRQ_HANDLED);
 assert(s2mpu15_keys_release_irq_handler(11,&data) == IRQ_HANDLED);
#ifdef A54X_RAMROOT_INPUT
 assert(used == 2 && log_code[0] == 116 && log_value[0] == 1 && log_value[1] == 0);
 assert(!pending[0] && !pending[1]);
 flush_work(); assert(used == 2);
 /* Hold/repeated IRQ: Linux input filtering suppresses phantom repetitions. */
 s2mpu15_keys_press_irq_handler(10,&data);
 s2mpu15_keys_press_irq_handler(10,&data); assert(used == 3 && states[116] == 1);
 s2mpu15_keys_release_irq_handler(11,&data); assert(used == 4 && states[116] == 0);
 s2mpu15_keys_release_irq_handler(11,&data); assert(used == 4);
 /* Two simultaneous physical buttons maintain independent states. */
 s2mpu15_keys_press_irq_handler(10,&data); s2mpu15_keys_press_irq_handler(12,&data);
 assert(states[116] && states[114]);
 s2mpu15_keys_release_irq_handler(11,&data); assert(!states[116] && states[114]);
 s2mpu15_keys_release_irq_handler(13,&data); assert(!states[114]);
 assert(used == 8);
 for (i = 0; i < 20; i++) {
  s2mpu15_keys_press_irq_handler(10,&data); s2mpu15_keys_release_irq_handler(11,&data);
  s2mpu15_keys_press_irq_handler(12,&data); s2mpu15_keys_release_irq_handler(13,&data);
 }
 assert(used == 88 && !states[116] && !states[114]);
 /* A suspended flag must not manufacture a second assumed key press. */
 data.button_data[0].suspended = true;
 i = raw_press; s2mpu15_keys_press_irq_handler(10,&data); assert(raw_press == i + 1);
 s2mpu15_keys_release_irq_handler(11,&data); assert(used == 90);
 assert(!wake_active && relax_calls >= stay_calls && sync_calls >= used);
 i = used; s2mpu15_keys_press_irq_handler(999,&data); s2mpu15_keys_release_irq_handler(999,&data);
 assert(used == i);
 /* The work API remains unused in this opt-in path. */
 assert(queue_delayed_work(NULL,&data.button_data[0].key_work,0) == 1);
 pending[0] = 0;
#else
 flush_work();
 /* Reproduces the actual baseline bug: queued report sees final released=false. */
 assert(used == 0 && states[116] == 0);
 assert(stay_calls == 1 && relax_calls == 0 && sync_calls == 1);
#endif
 return 0;
}
'''


def main():
    directory = OUT / 'key-driver-source'
    results = []
    with tempfile.TemporaryDirectory(prefix='a54x-key-edges-') as temp:
        work = Path(temp)
        for name, flag in (('s2mpu15_key_8835.stock.c', False), ('s2mpu15_key_8835.c', True)):
            source = (directory / name).read_text()
            names = ('s2mpu15_keys_wake_lock_timeout', 's2mpu15_keys_power_report_event',
                     's2mpu15_keys_press_irq_handler', 's2mpu15_keys_release_irq_handler')
            harness = PRELUDE + '\n'.join(function(source, n) for n in names) + MAIN
            path = work / ('fixed.c' if flag else 'stock.c')
            path.write_text(harness)
            binary = path.with_suffix('')
            subprocess.run(['gcc', '-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror',
                            *(['-DA54X_RAMROOT_INPUT'] if flag else []), str(path), '-o', str(binary)], check=True)
            subprocess.run([str(binary)], check=True)
            results.append({'source': name, 'source_sha256': hashlib.sha256((directory / name).read_bytes()).hexdigest(),
                            'passed': True, 'baseline_edge_loss_reproduced': not flag,
                            'fixed_press_release_pairs_verified': 45 if flag else 0})
    report = {'passed': True, 'actual_driver_irq_callbacks_extracted': True,
              'rapid_opposite_edges_preserved': True, 'two_buttons_independent': True,
              'duplicate_ev_key_values_filtered': True, 'no_assumed_suspend_press': True,
              'unmatched_irq_ignored': True, 'wake_lock_released_after_irq': True,
              'source_tests': results, 'physical_hardware_tested': False}
    (OUT / 'key-edge-host-tests.json').write_text(json.dumps(report, indent=2) + '\n')
    print('PASS baseline rapid edge loss reproduced; opt-in callbacks preserve 45 physical edge pairs in mock')
    print('PASS duplicate IRQ filtering, independent buttons, suspended flag, unmatched IRQ and wake lock release')


if __name__ == '__main__':
    main()
