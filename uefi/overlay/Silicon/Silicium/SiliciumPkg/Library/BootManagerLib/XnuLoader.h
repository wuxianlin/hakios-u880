#ifndef _XNU_LOADER_H_
#define _XNU_LOADER_H_

//
// The boot shim copies everything appended after the UEFI FD -- an "XNUP" container -- to this address, when it is
// built with PAYLOAD_BASE (uefi/build.sh of the device does that). The region is reserved in the device's memory
// map ("XNU_Payload"), and arch/arm64/boot/src/conventions.h of HakiOS has the same number: the loader is built
// with LOADER_CFLAGS="-DPAYLOAD_BASE=0xBFA00000ULL".
//
// Where, and why not elsewhere: HakiOS's default, 0xF0000000, is the tablet's trust_ui_vm region from 0xF3800000
// on, so 64 MB do not fit there. 0xEE000000, free in the device tree's reserved-memory, lies within what Android's
// kernel reserves (0xE7400000 to 0xFC800000: /proc/iomem), and with the payload copied there the firmware never
// started. So the payload has the top 64 MB of what was the firmware's heap (DXE_Heap is 0x17A00000 with the patch,
// not 0x1BA00000), as on the OnePlus 13: RAM the firmware owns, and far from where the boot loader puts the image.
//
#define XNU_PAYLOAD_BASE      0xBFA00000ULL
#define XNU_PAYLOAD_MAX_SIZE  0x04000000ULL
#define XNU_PAYLOAD_MAGIC     0x50554E58 // "XNUP"

// How long the screen keeps what it says when the loader cannot be started or comes back (microseconds), before
// the reset.
#define DIAG_HOLD            10000000

typedef struct {
  UINT32 Magic;
  UINT32 Size;
} XNU_PAYLOAD_HEADER;

// The header is followed by entries; an empty name ends the list.
typedef struct {
  CHAR8  Name[16];
  UINT32 Size;
  UINT32 Reserved;
  // UINT8 Data[Size], padded to 16 bytes
} XNU_PAYLOAD_ENTRY;

// The raw GPT partition that receives the text log (read back from Android): the tablet's, the one the
// loader keeps its own log in.
#define XNU_LOG_PARTITION  L"logdump"
// Where in it this stage's log goes: the partition is 512 MB, and the loader writes its own log from its first block.
#define XNU_LOG_OFFSET     SIZE_1MB

BOOLEAN
XnuPayloadPresent (
  VOID
  );

// The boot manager calls this right after its logo, before the loader is started: on the screen what the stage sees
// of the firmware (XnuLoader.c) -- for a bring-up whose log has no way off the tablet.
VOID
XnuDiagnosticHold (
  VOID
  );

// The boot manager calls this right after its logo: it starts the loader from the payload when there is one, and
// returns at once when there is not.
VOID
XnuLoaderMain (
  VOID
  );

// The boot manager leaves its trace in the same log.
EFI_STATUS
XnuLogInit (
  VOID
  );

VOID
XnuLogFlush (
  VOID
  );

VOID
EFIAPI
XnuLog (
  IN CONST CHAR8  *Format,
  ...
  );

#endif // _XNU_LOADER_H_
