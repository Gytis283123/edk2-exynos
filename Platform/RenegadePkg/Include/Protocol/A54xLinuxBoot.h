/** @file
  A54x Linux handoff protocol: start the embedded kernel from BDS context.

  Copyright (c) 2024, Galaxy A54 5G (SM-A546B) port contributors.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef A54X_LINUX_BOOT_PROTOCOL_H_
#define A54X_LINUX_BOOT_PROTOCOL_H_

#include <Uefi.h>

#define RENEGADE_A54X_LINUX_BOOT_PROTOCOL_GUID \
  { 0xa54f1a31, 0x9e5b, 0x4c22, { 0x8b, 0x76, 0x2e, 0x91, 0x44, 0xc0, 0x31, 0x5a } }

typedef struct _RENEGADE_A54X_LINUX_BOOT_PROTOCOL RENEGADE_A54X_LINUX_BOOT_PROTOCOL;

typedef
EFI_STATUS
(EFIAPI *RENEGADE_A54X_LINUX_BOOT_START)(
  IN RENEGADE_A54X_LINUX_BOOT_PROTOCOL  *This
  );

struct _RENEGADE_A54X_LINUX_BOOT_PROTOCOL {
  RENEGADE_A54X_LINUX_BOOT_START  Start;
};

extern EFI_GUID  gRenegadeA54xLinuxBootProtocolGuid;

#endif
