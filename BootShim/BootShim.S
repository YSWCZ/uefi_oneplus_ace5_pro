/* v12: bytes of payload appended after the firmware volume inside this same
   kernel image. 0 for a plain build. */
#ifndef EMBEDDED_PAYLOAD_SIZE
#define EMBEDDED_PAYLOAD_SIZE 0
#endif

_Head:
  adr   x1, _Payload    /* Set _Entry address */
  b     _Start          /* Jump to the real code */

#if REQUIRES_KERNEL_HEADER == 1
_StackBase:
  .quad FD_BASE         /* Text Offset */

_StackSize:
  .quad FD_SIZE + (_Payload - _Head) + EMBEDDED_PAYLOAD_SIZE /* shim + FD + payload */
  .quad 0               /* Flags */
  .quad 0               /* Reserved */
  .quad 0               /* Reserved */
  .quad 0               /* Reserved */
  .ascii "ARM\x64"      /* ARM64 Magic */
  .long 0               /* Reserved */
#endif

_Start:
  mov   x4, x1
  ldr   x5, =FD_BASE
  cmp   x4, x5
  beq   _Entry
  ldr   x6,  =FD_SIZE

_CopyLoop:
  ldp   x2, x3, [x4], #16
  stp   x2, x3, [x5], #16
  subs  x6, x6, #16
  b.ne  _CopyLoop
  ldr   x5, =FD_BASE

_Entry:
  /* Publish the copied instructions before executing them. */
  dsb   sy
  mrs   x9, ctr_el0
  ubfx  x9, x9, #16, #4
  mov   x10, #4
  lsl   x9, x10, x9
  sub   x10, x9, #1
  bic   x8, x5, x10
  ldr   x7, =FD_SIZE
  add   x7, x5, x7

_CleanLoop:
  dc    cvac, x8
  add   x8, x8, x9
  cmp   x8, x7
  b.lo  _CleanLoop
  dsb   sy
  ic    iallu
  dsb   sy
  isb

  /*
    v12: hand the embedded payload to SEC.

    _CopyLoop only moved FD_SIZE bytes, so the payload is still where the
    bootloader put it: immediately after the firmware volume in this image.
    x0 (the device tree the bootloader passed in) is untouched and must stay
    that way; the payload address goes in x1, which SEC forwards to
    CaptureLinuxPayload().
  */
  adr   x1, _Payload
  ldr   x2, =FD_SIZE
  add   x1, x1, x2

  br    x5

_Dead:
  b     _Dead

.text
.ltorg
.align 4

_Payload:
