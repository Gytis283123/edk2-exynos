#!/bin/sh
# This runs inside the real PTY. The framebuffer app only renders its output.
set -e
[ "$(uname -s)" = Linux ]
[ -r /proc/version ]

printf '$ uname -srm\n'
uname -srm
printf '\n$ tty\n'
tty
printf '\n$ /etc/boot-success.sh\n\n'
printf 'SUCCESSFULLY BOOTED\n\n'
printf 'Minimal Linux is running from RAM.\n'
printf 'BusyBox shell on a real pseudoterminal.\n\n'
exec /bin/sh -i
