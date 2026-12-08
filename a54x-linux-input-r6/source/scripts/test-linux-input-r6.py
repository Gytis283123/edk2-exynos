#!/usr/bin/env python3
"""Exercise the actual R6 framebuffer and snapshot script without hardware."""
from pathlib import Path
import hashlib
import json
import os
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / 'out-a54x-linux-input-r6'
INIT = ROOT / 'edk2-exynos/tools/linux-init'


def main():
    OUT.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix='a54x-r6-integration-') as temporary:
        temp = Path(temporary)
        fixture = temp / 'render.c'
        fixture.write_text(r'''
#define HOST
#define A54X_LINUX_INPUT_R6
#define main old_integration_main
#include "FBTERM_PATH"
#undef main
#include <assert.h>
#include <string.h>
int main(int argc, char **argv) {
  int i; u64 initial;
  assert(argc == 2);
  FW = FSTRIDE = 1080; FH = 2340; FMT = 1;
  FB = calloc((size_t)FW * FH, 4); assert(FB);
  desktop_layout(); assert(wy == 240 * scale && INPUT_HEADER_EXTRA == 72);
  for(i=0;i<4;i++) assert(slen(physical_input_rows[i]) <= 53);
  ui_paint(0); initial=ui_frame_bytes; assert(initial == (u64)FW*FH*4);
  ui_paint(0); assert(ui_frame_bytes == 0);
  strcpy(physical_input_rows[1], "VolUp: event12 down=3 up=3 observed");
  ui_paint(0); assert(ui_frame_bytes > 0 && ui_frame_bytes < initial/10);
  strcpy(module_status, "LOADING synaptics_ts.ko");
  strcpy(module_wait_details, "INSERT synaptics_ts.ko elapsed=61s; kernel still running");
  ui_paint(0); assert(ui_frame_bytes > 0 && ui_frame_bytes < initial/5);
  assert(strcmp(module_status, "LOADING synaptics_ts.ko") == 0);
  ui_paint(0); assert(ui_frame_bytes == 0);
  assert(wy > (222 + 10)*scale);
  preview_ppm(argv[1]); ui_buffers_release(); free(FB);
  puts("PASS R6 header: four real-input rows, no terminal overlap, bounded redraw");
  return 0;
}
'''.replace('FBTERM_PATH', str(INIT / 'fbterm.c')))
        binary = temp / 'render'
        subprocess.run(['gcc', '-O1', '-g', '-fsanitize=address,undefined', '-fno-omit-frame-pointer',
                        '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                        str(fixture), '-o', str(binary)], check=True)
        subprocess.run([str(binary), str(OUT / 'input-header-host-preview.ppm')], check=True)
        run, sys, proc = [temp / name for name in ('run', 'sys', 'proc')]
        for path in (run, sys / 'firmware', proc / 'bus/input'):
            path.mkdir(parents=True)
        (sys / 'firmware/fdt').write_bytes(b'host fixture DTB, not phone evidence')
        (proc / 'version').write_text('host fixture kernel\n')
        (proc / 'bus/input/devices').write_text('host fixture input devices\n')
        (run / 'module-stage').write_text('phase=insmod-returned-1 module=synaptics_ts.ko\n')
        (run / 'module-failure').write_text('FAIL synaptics_ts.ko exit=1\nfixture symbol rejection\n')
        (run / 'module-wait').write_text('INSERT synaptics_ts.ko elapsed=61s; kernel still running\n')
        (run / 'module-attempts').mkdir()
        (run / 'module-attempts/synaptics_ts.ko.output').write_text(
            'MODULE_INSERT syscall=finit_module errno=8 result=failure\n')
        publish = temp / 'publish'
        publish.write_text('#!/bin/sh\n[ "$1" = --publish ] || exit 2\nexec /bin/mv "$2" "$3"\n')
        publish.chmod(0o755)
        dmesg = temp / 'dmesg'
        dmesg.write_text('#!/bin/sh\nprintf "fixture dmesg only\\n"\n')
        dmesg.chmod(0o755)
        env = dict(os.environ, A54X_RUN=str(run), A54X_SYS=str(sys), A54X_PROC=str(proc),
                   A54X_PUBLISH=str(publish), A54X_DMESG=str(dmesg))
        subprocess.run(['/bin/sh', str(INIT / 'input-snapshot-r6.sh'), '--once'], env=env, check=True, timeout=10)
        assert (run / 'running.dtb').read_bytes() == (sys / 'firmware/fdt').read_bytes()
        log = (run / 'input-runtime.log').read_text()
        assert 'fixture symbol rejection' in log and 'host fixture input devices' in log
        assert 'kernel still running' in log and 'syscall=finit_module errno=8' in log
        assert 'physical validation pending' in log
        assert (run / 'input-dmesg.log').read_text() == 'fixture dmesg only\n'
        for path in (INIT / 'minimal-init-input-r6.sh', INIT / 'load-input-r6.sh', INIT / 'input-snapshot-r6.sh'):
            subprocess.run(['/bin/sh', '-n', str(path)], check=True)
        print('PASS R6 snapshot: actual FDT, input inventory, retained module error and bounded dmesg in RAM')
    (OUT / 'integration-host-tests.json').write_text(json.dumps({
        'passed': True, 'environment': 'host renderer ASan/UBSan and shell with isolated sysfs/procfs fixtures',
        'frontend_source_sha256': hashlib.sha256((INIT / 'fbterm.c').read_bytes()).hexdigest(),
        'snapshot_source_sha256': hashlib.sha256((INIT / 'input-snapshot-r6.sh').read_bytes()).hexdigest(),
        'checks': ['four input summary rows', 'no header/terminal overlap', 'unchanged-frame no writes',
                   'bounded redraw', 'separate wait status preserves acknowledgement token',
                   'actual FDT capture', 'input inventory', 'module rejection preserved',
                   'numeric insertion evidence retained', 'shell syntax'],
        'physical_device_tested': False,
    }, indent=2) + '\n')


if __name__ == '__main__':
    main()
