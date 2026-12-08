#!/usr/bin/env python3
"""Execute the staged registration branch and the kernel's stock macros."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r6'
SRC = ROOT / 'kernel-a54x/Kernel.tar/Kernel'


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def macro(text, name):
    lines = text.splitlines(True)
    start = next(i for i, line in enumerate(lines) if line.startswith('#define ' + name + '('))
    end = start + 1
    while lines[end - 1].rstrip().endswith('\\'):
        end += 1
    return ''.join(lines[start:end])


PREAMBLE = r'''
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#define __init
#define __exit
struct i2c_driver { int identity; };
static struct i2c_driver synaptics_ts_driver = { 42 };
static int owner;
#define THIS_MODULE (&owner)
static int expected_result, registrations, removals, logs;
static char events[16];
static void event(char c) { size_t n=strlen(events); assert(n+1<sizeof(events)); events[n]=c; events[n+1]=0; }
static int i2c_register_driver(void *module, struct i2c_driver *driver) {
 assert(module==THIS_MODULE && driver==&synaptics_ts_driver && driver->identity==42);
 registrations++; event('R'); return expected_result;
}
static void i2c_del_driver(struct i2c_driver *driver) { assert(driver==&synaptics_ts_driver); removals++; event('D'); }
static void test_pr_info(const char *format, ...) {
 va_list ap; va_start(ap,format);
 if(logs==0) assert(strcmp(format,"A54X_TOUCH register enter\n")==0);
 else { assert(logs==1); assert(strcmp(format,"A54X_TOUCH register return=%d\n")==0); assert(va_arg(ap,int)==expected_result); }
 va_end(ap); logs++; event('L');
}
#define pr_info(...) test_pr_info(__VA_ARGS__)
#define module_init(fn) static int test_init(void) { return fn(); }
#define module_exit(fn) static void test_exit(void) { fn(); }
'''

TESTS = r'''
int main(void) {
 const int results[]={0,-11,-12,-16,-22,-517,1};
 for(size_t i=0;i<sizeof(results)/sizeof(results[0]);i++) {
  expected_result=results[i]; registrations=removals=logs=0; events[0]=0;
  assert(test_init()==expected_result); assert(registrations==1 && removals==0);
#ifdef A54X_RAMROOT_TOUCH
  assert(logs==2 && strcmp(events,"LRL")==0);
#else
  assert(logs==0 && strcmp(events,"R")==0);
#endif
  if(expected_result==0) {
   test_exit(); assert(removals==1 && registrations==1);
#ifdef A54X_RAMROOT_TOUCH
   assert(strcmp(events,"LRLD")==0);
#else
   assert(strcmp(events,"RD")==0);
#endif
  }
 }
 puts("PASS registration: unchanged result, owner/driver, one register call, ordered diagnostics and success cleanup");
 return 0;
}
'''


def main():
    spec = importlib.util.spec_from_file_location('registration_build', ROOT / 'scripts/build-a54x-linux-touch-r6.py')
    build = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(build)
    inherited = (build.BASE / 'driver-source/synaptics_core.c').read_text()
    staged_path = OUT / 'driver-source/synaptics_core.c'
    staged = staged_path.read_text()
    assert staged == inherited.replace(build.OLD_REGISTRATION, build.NEW_REGISTRATION)
    assert staged.count(build.NEW_REGISTRATION) == 1
    assert (OUT / 'driver-source/synaptics_interrupt.c').read_bytes() == (build.BASE / 'driver-source/synaptics_interrupt.c').read_bytes()
    provenance = json.loads((OUT / 'driver-source/provenance.json').read_text())
    for relative, hashes in provenance['sources'].items():
        assert hashes['modified_sha256'] == sha(OUT / 'driver-source' / Path(relative).name)
    i2c_header = (SRC / 'include/linux/i2c.h').read_text()
    driver_header = (SRC / 'include/linux/device/driver.h').read_text()
    macros = macro(i2c_header, 'i2c_add_driver') + macro(driver_header, 'module_driver') + macro(i2c_header, 'module_i2c_driver')
    source = PREAMBLE + macros + '\n' + build.NEW_REGISTRATION + '\n' + TESTS
    harness = OUT / 'registration-host-harness.c'
    harness.write_text(source, newline='\n')
    cc = os.environ.get('CC', 'cc')
    logs = []
    with tempfile.TemporaryDirectory(prefix='a54x-registration-r6-') as temporary:
        directory = Path(temporary)
        for variant, flags in (('ramroot', ['-DA54X_RAMROOT_TOUCH']), ('stock', [])):
            executable = directory / variant
            command = [cc, '-std=c11', '-Wall', '-Wextra', '-Werror', '-Wno-unused-function', '-O1', '-g']
            if os.name == 'posix':
                command += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
            command += flags + [str(harness), '-o', str(executable)]
            subprocess.run(command, check=True)
            output = subprocess.check_output([str(executable)], text=True)
            logs.append(variant + ': ' + output.strip())
        # Preprocess the stock branch against the actual header macros and
        # verify it remains exactly the inherited registration expansion.
        old = directory / 'old.c'
        old.write_text(macros + '\n' + build.OLD_REGISTRATION + '\n')
        new = directory / 'new.c'
        new.write_text(macros + '\n' + build.NEW_REGISTRATION + '\n')
        baseline = subprocess.check_output([cc, '-E', '-P', str(old)])
        current = subprocess.check_output([cc, '-E', '-P', str(new)])
        assert baseline.split() == current.split()
    binary = OUT / 'touch-modules/synaptics_ts.ko'
    binary_report = None
    if binary.exists():
        blob = binary.read_bytes()
        assert all(marker.encode() in blob for marker in provenance['registration_markers'])
        disassembly = subprocess.check_output(['llvm-objdump', '-dr', '--section=.init.text', str(binary)], text=True)
        assert disassembly.count('R_AARCH64_CALL26\ti2c_register_driver') == 1
        assert disassembly.count('R_AARCH64_CALL26\t_printk') == 2
        binary_report = {'sha256': sha(binary), 'single_registration_call': True,
                         'two_printk_calls_in_init': True, 'markers_present': True}
    report = {'passed': True, 'source_sha256': sha(staged_path), 'harness_sha256': sha(harness),
              'inherited_probe_and_other_source_text_unchanged': True,
              'inherited_interrupt_source_unchanged': True,
              'actual_kernel_registration_macros_executed': True,
              'return_values_tested': [0, -11, -12, -16, -22, -517, 1],
              'one_registration_per_init': True, 'owner_and_driver_identity_checked': True,
              'registration_entry_return_log_order_checked': True,
              'successful_exit_unregisters_once': True,
              'stock_preprocessed_registration_unchanged': True,
              'asan_ubsan': os.name == 'posix', 'binary': binary_report,
              'physical_device_tested': False, 'results': logs}
    (OUT / 'registration-host-tests.json').write_text(json.dumps(report, indent=2) + '\n')
    (OUT / 'registration-host-tests.log').write_text('\n'.join(logs) + '\n')
    print('\n'.join(logs))


if __name__ == '__main__':
    main()
