/** @file
  HakiOS on the Alldocube U880: what the stage's watchdog and the loader agree on.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef _XNU_WATCHDOG_DXE_H_
#define _XNU_WATCHDOG_DXE_H_

//
// How long the firmware has, from this driver's dispatch, to start the loader (seconds). The firmware reaches
// the loader in about ten seconds; a list of drivers that is being tried may take longer, or never.
//
#define XNU_STAGE_WATCHDOG_SECONDS  240

//
// Where the boot shim copies the "XNUP" container to when it is built with PAYLOAD_BASE (SiliciumPkg's
// BootManagerLib has the same number, XnuLoader.h).
//
#define XNU_PAYLOAD_BASE   0xBFA00000ULL
#define XNU_PAYLOAD_MAGIC  0x50554E58 // "XNUP"

//
// Installed by HakiOS's loader (arch/arm64/boot/loader.c) at its first instructions: from there the tablet is
// the loader's to bring back.
//
extern EFI_GUID  gXnuLoaderAliveGuid;

EFI_GUID  gXnuLoaderAliveGuid = { 0x6D2F1C44, 0x7A0B, 0x4E5E, { 0x9A, 0x31, 0xD7, 0x52, 0x08, 0xC3, 0xEE, 0x71 } };

STATIC
BOOLEAN
XnuPayloadPresent (
  VOID
  )
{
  return *(volatile UINT32 *)(UINTN)XNU_PAYLOAD_BASE == XNU_PAYLOAD_MAGIC;
}

#endif // _XNU_WATCHDOG_DXE_H_
