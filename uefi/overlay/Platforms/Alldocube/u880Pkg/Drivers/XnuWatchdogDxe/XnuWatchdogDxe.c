/**
  HakiOS on the Alldocube U880: the stage's watchdog.

  Dispatched first of the firmware's drivers (APRIORI), it is the tablet's way back while the firmware has a
  payload in RAM and the loader has not started yet: the drivers are connected, and a driver's Start that
  waits for ever waits for the power key (an experimental driver list did that on 2026-12-03). A timer,
  XNU_STAGE_WATCHDOG_SECONDS from here; when it runs out and the loader has not said it is alive -- the
  protocol below, installed by the loader at its first instructions -- the tablet is reset, and comes up
  in Android. Once the loader has started it is the loader's business: its own dead-man switch, and the
  hypervisor's watchdog it feeds. Without a payload in RAM (the firmware's own flow) nothing is armed.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/DebugLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiDriverEntryPoint.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#include "XnuWatchdogDxe.h"

STATIC EFI_EVENT  mTimer;

STATIC
VOID
EFIAPI
WatchdogExpired (
  IN EFI_EVENT  Event,
  IN VOID       *Context
  )
{
  VOID  *Alive;

  if (!EFI_ERROR (gBS->LocateProtocol (&gXnuLoaderAliveGuid, NULL, &Alive))) {
    return;
  }

  DEBUG ((
    DEBUG_ERROR,
    "XnuWatchdog: the loader has not started in %d s: the tablet is reset\n",
    XNU_STAGE_WATCHDOG_SECONDS
    ));
  if (gST->ConOut != NULL) {
    gST->ConOut->OutputString (
                  gST->ConOut,
                  L"XnuWatchdog: the loader has not started in time: resetting to Android\r\n"
                  );
  }

  gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
}

EFI_STATUS
EFIAPI
XnuWatchdogDxeEntryPoint (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  EFI_STATUS  Status;

  if (!XnuPayloadPresent ()) {
    return EFI_SUCCESS;
  }

  Status = gBS->CreateEvent (
                  EVT_NOTIFY_SIGNAL | EVT_TIMER,
                  TPL_CALLBACK,
                  WatchdogExpired,
                  NULL,
                  &mTimer
                  );
  if (EFI_ERROR (Status)) {
    return Status;
  }

  Status = gBS->SetTimer (mTimer, TimerRelative, XNU_STAGE_WATCHDOG_SECONDS * 10000000ULL);
  if (EFI_ERROR (Status)) {
    gBS->CloseEvent (mTimer);
    return Status;
  }

  return EFI_SUCCESS;
}
