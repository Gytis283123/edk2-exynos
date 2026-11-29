@echo -off
cls
echo A54X UEFI Shell - v13.19
echo ===========================
echo
echo If you can read this whole line, the panel is fine.
echo The firmware drew it; nothing else is running.
echo
map -r
if exist fs0:\README.TXT then
  echo FS0: embedded A54X ESP - mounted
  ls fs0:\
else
  echo WARNING: the ESP did not bind (no fs0:\README.TXT)
endif
echo
echo No input device yet: everything above ran by itself.
echo v13.19: v13.14 firmware + kernel in the image, driver out.