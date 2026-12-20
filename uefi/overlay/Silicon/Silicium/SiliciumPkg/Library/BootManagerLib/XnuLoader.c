/**
  HakiOS on the Alldocube U880: the stage between this firmware's boot manager and the loader.

  The boot shim, built with PAYLOAD_BASE, copies the "XNUP" container that follows the firmware image to
  XNU_PAYLOAD_BASE, a region the device's memory map reserves ("XNU_Payload"). The boot manager calls
  XnuLoaderMain () right after its logo: the loader ("loader.efi", an entry of the container) is started
  straight from memory, as on the OnePlus 13 (dodge), whose stage this is modelled on. Before that, what a
  bring-up needs of the firmware is written to the tablet's logdump partition: the CPU, the display, the
  memory map, the payload.

  What is not done here, and why: the hypervisor's virtual watchdog is left as XBL left it, armed. On the
  OnePlus 13 the firmware's own storage scans outlasted its bite, so that port calms it first; here the
  boot manager reaches the loader within seconds, the loader arms and pets the watchdog from its first
  instructions, and should the firmware hang before that, the tablet resets by itself.

  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>

#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiRuntimeServicesTableLib.h>

#include <Protocol/BlockIo.h>
#include <Protocol/GraphicsOutput.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>

#include "XnuLoader.h"

#define LOG_SIZE     SIZE_256KB

STATIC CHAR8  *mLog;
STATIC UINTN   mLogLen;

STATIC VOID FlushLog (VOID);

// a line on the firmware's console (the screen), as well as into the log
STATIC
VOID
Say (
  IN CONST CHAR16  *Format,
  ...
  )
{
  VA_LIST  Marker;
  CHAR16   Line[256];

  VA_START (Marker, Format);
  UnicodeVSPrint (Line, sizeof (Line), Format, Marker);
  VA_END (Marker);
  if (gST->ConOut != NULL) {
    gST->ConOut->OutputString (gST->ConOut, Line);
  }
}

EFI_STATUS
XnuLogInit (
  VOID
  )
{
  if (mLog == NULL) {
    mLog = AllocateZeroPool (LOG_SIZE);
  }

  return mLog != NULL ? EFI_SUCCESS : EFI_OUT_OF_RESOURCES;
}

VOID
EFIAPI
XnuLog (
  IN CONST CHAR8  *Format,
  ...
  )
{
  VA_LIST  Marker;

  if (mLog == NULL || mLogLen >= LOG_SIZE - 512) {
    return;
  }

  VA_START (Marker, Format);
  mLogLen += AsciiVSPrint (mLog + mLogLen, LOG_SIZE - mLogLen, Format, Marker);
  VA_END (Marker);
}

VOID
XnuLogFlush (
  VOID
  )
{
  FlushLog ();
}

#define READ_SYSREG(Name) ({ UINT64 _Value; __asm__ volatile ("mrs %0, " #Name : "=r" (_Value)); _Value; })

// A translation check (AT instruction) first: the payload address is only mapped when the
// device's memory map lists it; reading it unmapped would take the firmware down.
STATIC
BOOLEAN
Mapped (
  IN UINT64  Address
  )
{
  UINT64  El, Par;

  __asm__ volatile ("mrs %0, CurrentEL" : "=r" (El));
  if (El == 4) {
    __asm__ volatile ("at s1e1r, %1; isb; mrs %0, par_el1" : "=r" (Par) : "r" (Address) : "memory");
  } else {
    __asm__ volatile ("at s1e2r, %1; isb; mrs %0, par_el1" : "=r" (Par) : "r" (Address) : "memory");
  }

  return (Par & BIT0) == 0;
}

BOOLEAN
XnuPayloadPresent (
  VOID
  )
{
  XNU_PAYLOAD_HEADER  *Header = (XNU_PAYLOAD_HEADER *)(UINTN)XNU_PAYLOAD_BASE;

  return Mapped ((UINT64)Header)
         && Header->Magic == XNU_PAYLOAD_MAGIC
         && Header->Size <= XNU_PAYLOAD_MAX_SIZE;
}

STATIC
EFI_BLOCK_IO_PROTOCOL *
FindPartition (
  IN CONST CHAR16  *Name
  )
{
  EFI_STATUS   Status;
  EFI_HANDLE   *Handles;
  UINTN        Count;

  Status = gBS->LocateHandleBuffer (ByProtocol, &gEfiPartitionInfoProtocolGuid, NULL, &Count, &Handles);
  if (EFI_ERROR (Status)) {
    return NULL;
  }

  for (UINTN i = 0; i < Count; i++) {
    EFI_PARTITION_INFO_PROTOCOL  *Info;
    EFI_BLOCK_IO_PROTOCOL        *BlockIo;

    Status = gBS->HandleProtocol (Handles[i], &gEfiPartitionInfoProtocolGuid, (VOID **)&Info);
    if (EFI_ERROR (Status) || Info->Type != PARTITION_TYPE_GPT) {
      continue;
    }

    if (StrnCmp (Info->Info.Gpt.PartitionName, Name, 36) != 0) {
      continue;
    }

    Status = gBS->HandleProtocol (Handles[i], &gEfiBlockIoProtocolGuid, (VOID **)&BlockIo);
    if (!EFI_ERROR (Status)) {
      return BlockIo;
    }
  }

  return NULL;
}

// the protocol the loader takes USB through (the stock Qualcomm one: arch/arm64/boot/src/usb.c of the kernel's
// repository has the same number)
STATIC CONST EFI_GUID  mQcomUsbDeviceGuid = { 0xd9d9ce48, 0x44b8, 0x4f49, { 0x8e, 0x3e, 0x2a, 0x3b, 0x92, 0x7d, 0xc6, 0xc1 } };

STATIC
UINTN
HandlesOf (
  IN EFI_GUID  *Protocol
  )
{
  EFI_HANDLE  *Handles;
  UINTN       Count = 0;

  if (!EFI_ERROR (gBS->LocateHandleBuffer (ByProtocol, Protocol, NULL, &Count, &Handles))) {
    FreePool (Handles);
  }

  return Count;
}

VOID
XnuDiagnosticHold (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;
  VOID                          *Protocol;
  EFI_BLOCK_IO_PROTOCOL         *BlockIo;

  if (!XnuPayloadPresent ()) {
    return;
  }

  Say (L"\r\nXnuLoader (u880), diagnostics: the payload is at %x, %x bytes after its header\r\n",
    (UINT64)XNU_PAYLOAD_BASE, ((XNU_PAYLOAD_HEADER *)(UINTN)XNU_PAYLOAD_BASE)->Size);
  Say (L"handles: PartitionInfo %d, BlockIo %d, SimpleFileSystem %d\r\n",
    HandlesOf (&gEfiPartitionInfoProtocolGuid), HandlesOf (&gEfiBlockIoProtocolGuid), HandlesOf (&gEfiSimpleFileSystemProtocolGuid));
  Status = gBS->LocateProtocol ((EFI_GUID *)&mQcomUsbDeviceGuid, NULL, &Protocol);
  Say (L"USB: the Qualcomm device protocol %s\r\n", EFI_ERROR (Status) ? L"is not there" : L"is there");
  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (!EFI_ERROR (Status)) {
    Say (L"display: %d x %d at %x\r\n", Gop->Mode->Info->HorizontalResolution, Gop->Mode->Info->VerticalResolution, Gop->Mode->FrameBufferBase);
  }

  BlockIo = FindPartition (XNU_LOG_PARTITION);
  Say (L"the log's partition (%s): %s\r\n", XNU_LOG_PARTITION,
    BlockIo == NULL ? L"not found" : (BlockIo->Media->ReadOnly ? L"found, read only" : L"found, writable"));

  Say (L"the loader starts\r\n");
}

STATIC
VOID
FlushLog (
  VOID
  ){
  EFI_STATUS             Status;
  EFI_BLOCK_IO_PROTOCOL  *BlockIo;
  UINTN                  BlockSize;
  UINTN                  WriteSize;

  if (mLog == NULL || mLogLen == 0) {
    return;
  }

  BlockIo = FindPartition (XNU_LOG_PARTITION);
  if (BlockIo == NULL) {
    return;
  }

  BlockSize = BlockIo->Media->BlockSize;
  WriteSize = ALIGN_VALUE (mLogLen + 1, BlockSize);

  // (at XNU_LOG_OFFSET: the loader writes its own log from the partition's first block)
  Status = BlockIo->WriteBlocks (BlockIo, BlockIo->Media->MediaId, XNU_LOG_OFFSET / BlockSize, WriteSize, mLog);
  if (!EFI_ERROR (Status)) {
    BlockIo->FlushBlocks (BlockIo);
  }
}

//
// The payload is a list of named blobs. Its "loader.efi" is HakiOS's loader: started straight from
// memory, so that the loader and what travels with it are iterated on without this firmware being
// rebuilt.
//
STATIC
EFI_STATUS
StartPayloadLoader (
  VOID
  )
{
  XNU_PAYLOAD_HEADER  *Header = (XNU_PAYLOAD_HEADER *)(UINTN)XNU_PAYLOAD_BASE;
  XNU_PAYLOAD_ENTRY   *Entry;
  UINT8               *Cursor;
  UINT8               *End;
  EFI_STATUS           Status;
  EFI_HANDLE           Handle;

  Cursor = (UINT8 *)(Header + 1);
  End    = Cursor + Header->Size;

  while (Cursor + sizeof (XNU_PAYLOAD_ENTRY) <= End) {
    Entry = (XNU_PAYLOAD_ENTRY *)Cursor;

    if (Entry->Name[0] == 0) {
      break;
    }

    if (AsciiStrnCmp (Entry->Name, "loader.efi", sizeof (Entry->Name)) == 0) {
      XnuLog ("[payload] loader.efi at %lx size=%x: LoadImage...\n", (UINT64)(Entry + 1), Entry->Size);
      FlushLog ();

      Status = gBS->LoadImage (FALSE, gImageHandle, NULL, Entry + 1, Entry->Size, &Handle);
      if (EFI_ERROR (Status)) {
        XnuLog ("[payload] LoadImage: %r\n", Status);
        Say (L"XnuLoader (u880): loader.efi could not be loaded: %r -- the reset in 10 s\r\n", Status);
        gBS->Stall (DIAG_HOLD);
        return Status;
      }

      XnuLog ("[payload] StartImage...\n");
      FlushLog ();

      Status = gBS->StartImage (Handle, NULL, NULL);
      XnuLog ("[payload] StartImage returned: %r\n", Status);
      return Status;
    }

    Cursor += sizeof (XNU_PAYLOAD_ENTRY) + ALIGN_VALUE (Entry->Size, 16);
  }

  XnuLog ("[payload] no loader.efi in the container\n");
  Say (L"XnuLoader (u880): no loader.efi in the payload -- the reset in 10 s\r\n");
  gBS->Stall (DIAG_HOLD);
  return EFI_NOT_FOUND;
}

STATIC
VOID
LogCpu (
  VOID
  )
{
  XnuLog ("[cpu]\n");
  XnuLog ("CurrentEL=%lx\n", READ_SYSREG (CurrentEL) >> 2);
  XnuLog ("MIDR_EL1=%016lx\n", READ_SYSREG (MIDR_EL1));
  XnuLog ("ID_AA64MMFR0_EL1=%016lx\n", READ_SYSREG (ID_AA64MMFR0_EL1));
  XnuLog ("ID_AA64MMFR1_EL1=%016lx\n", READ_SYSREG (ID_AA64MMFR1_EL1));
  XnuLog ("ID_AA64MMFR2_EL1=%016lx\n", READ_SYSREG (ID_AA64MMFR2_EL1));
  XnuLog ("ID_AA64PFR0_EL1=%016lx\n", READ_SYSREG (ID_AA64PFR0_EL1));
  XnuLog ("ID_AA64PFR1_EL1=%016lx\n", READ_SYSREG (ID_AA64PFR1_EL1));
  XnuLog ("ID_AA64ISAR0_EL1=%016lx\n", READ_SYSREG (ID_AA64ISAR0_EL1));
  XnuLog ("ID_AA64ISAR1_EL1=%016lx\n", READ_SYSREG (ID_AA64ISAR1_EL1));
  XnuLog ("ID_AA64DFR0_EL1=%016lx\n", READ_SYSREG (ID_AA64DFR0_EL1));
  XnuLog ("SCTLR_EL1=%016lx\n", READ_SYSREG (SCTLR_EL1));
  XnuLog ("TCR_EL1=%016lx\n", READ_SYSREG (TCR_EL1));
  XnuLog ("MAIR_EL1=%016lx\n", READ_SYSREG (MAIR_EL1));
  XnuLog ("TTBR0_EL1=%016lx\n", READ_SYSREG (TTBR0_EL1));
  XnuLog ("VBAR_EL1=%016lx\n", READ_SYSREG (VBAR_EL1));
  XnuLog ("CNTFRQ_EL0=%ld\n", READ_SYSREG (CNTFRQ_EL0));
  XnuLog ("MPIDR_EL1=%016lx\n", READ_SYSREG (MPIDR_EL1));
  XnuLog ("DAIF=%lx\n", READ_SYSREG (DAIF));
}

STATIC
VOID
LogDisplay (
  VOID
  )
{
  EFI_STATUS                    Status;
  EFI_GRAPHICS_OUTPUT_PROTOCOL  *Gop;

  XnuLog ("[display]\n");

  Status = gBS->LocateProtocol (&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&Gop);
  if (EFI_ERROR (Status)) {
    XnuLog ("gop=missing status=%r\n", Status);
    return;
  }

  XnuLog ("fb_base=%lx fb_size=%lx\n", Gop->Mode->FrameBufferBase, (UINT64)Gop->Mode->FrameBufferSize);
  XnuLog ("width=%d height=%d stride=%d format=%d\n",
    Gop->Mode->Info->HorizontalResolution, Gop->Mode->Info->VerticalResolution,
    Gop->Mode->Info->PixelsPerScanLine, Gop->Mode->Info->PixelFormat);
}

STATIC
VOID
LogMemoryMap (
  VOID
  )
{
  EFI_STATUS             Status;
  EFI_MEMORY_DESCRIPTOR  *Map;
  UINTN                  MapSize = 0;
  UINTN                  MapKey;
  UINTN                  DescSize;
  UINT32                 DescVersion;

  XnuLog ("[memmap]\n");

  Status = gBS->GetMemoryMap (&MapSize, NULL, &MapKey, &DescSize, &DescVersion);
  if (Status != EFI_BUFFER_TOO_SMALL) {
    XnuLog ("getmemorymap status=%r\n", Status);
    return;
  }

  MapSize += SIZE_4KB;
  Map      = AllocatePool (MapSize);
  if (Map == NULL) {
    return;
  }

  Status = gBS->GetMemoryMap (&MapSize, Map, &MapKey, &DescSize, &DescVersion);
  if (EFI_ERROR (Status)) {
    XnuLog ("getmemorymap status=%r\n", Status);
    return;
  }

  for (UINTN Offset = 0; Offset < MapSize; Offset += DescSize) {
    EFI_MEMORY_DESCRIPTOR  *Desc = (EFI_MEMORY_DESCRIPTOR *)((UINT8 *)Map + Offset);

    XnuLog ("%016lx %016lx type=%d attr=%lx\n", Desc->PhysicalStart,
      Desc->PhysicalStart + EFI_PAGES_TO_SIZE (Desc->NumberOfPages), Desc->Type, Desc->Attribute);
  }

  FreePool (Map);
}

STATIC
VOID
LogPayload (
  VOID
  )
{
  XNU_PAYLOAD_HEADER  *Header = (XNU_PAYLOAD_HEADER *)(UINTN)XNU_PAYLOAD_BASE;
  XNU_PAYLOAD_ENTRY   *Entry;
  UINT8               *Cursor;
  UINT8               *End;
  CHAR8               Name[sizeof (Entry->Name) + 1];

  XnuLog ("[payload]\n");
  XnuLog ("base=%lx magic=%08x size=%x\n", (UINT64)XNU_PAYLOAD_BASE, Header->Magic, Header->Size);

  Cursor = (UINT8 *)(Header + 1);
  End    = Cursor + Header->Size;

  while (Cursor + sizeof (XNU_PAYLOAD_ENTRY) <= End) {
    Entry = (XNU_PAYLOAD_ENTRY *)Cursor;

    if (Entry->Name[0] == 0) {
      break;
    }

    CopyMem (Name, Entry->Name, sizeof (Entry->Name));
    Name[sizeof (Entry->Name)] = 0;
    XnuLog ("entry '%a' size=%x\n", Name, Entry->Size);

    Cursor += sizeof (XNU_PAYLOAD_ENTRY) + ALIGN_VALUE (Entry->Size, 16);
  }
}

VOID
XnuLoaderMain (
  VOID
  )
{
  EFI_TIME   Time;
  EFI_STATUS Status;

  if (!XnuPayloadPresent ()) {
    // No payload in this image: the firmware's own boot flow goes on.
    return;
  }

  if (!EFI_ERROR (XnuLogInit ())) {
    XnuLog ("== XNULOADER LOG u880 v1 ==\n");

    if (!EFI_ERROR (gRT->GetTime (&Time, NULL))) {
      XnuLog ("time=%04d-%02d-%02d %02d:%02d:%02d\n", Time.Year, Time.Month, Time.Day, Time.Hour, Time.Minute, Time.Second);
    }

    FlushLog ();
    LogCpu ();
    FlushLog ();
    LogDisplay ();
    FlushLog ();
    LogMemoryMap ();
    FlushLog ();
    LogPayload ();
    XnuLog ("== BEFORE PAYLOAD ==\n");
    FlushLog ();
  }

  // Normally does not return; whatever it leaves behind, the log above is on the flash.
  Status = StartPayloadLoader ();

  if (mLog != NULL) {
    XnuLog ("== END ==\n");
    FlushLog ();
  }

  // (the loader came back: what it said is above on the screen; the reset waits DIAG_HOLD)
  Say (L"XnuLoader (u880): the loader came back (%r) -- the reset in 10 s\r\n", Status);
  gBS->Stall (DIAG_HOLD);

  // The tablet is unattended: always come back to Android.
  gRT->ResetSystem (EfiResetCold, EFI_SUCCESS, 0, NULL);
  CpuDeadLoop ();
}
