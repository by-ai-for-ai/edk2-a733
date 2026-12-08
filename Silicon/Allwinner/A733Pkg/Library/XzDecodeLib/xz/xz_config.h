/** @file
  xz_config.h for building XZ Embedded's LZMA2 decoder inside EDK2 (edk2-a733).

  XZ Embedded's own userspace/xz_config.h maps its helpers onto libc; here they map onto EDK2 library calls
  (implemented in ../XzDecodeLib.c). Only the single-call decoder is built (XZ_DEC_SINGLE): the caller's output
  buffer is the dictionary, so no dictionary allocation happens. This file is ours; everything else in this
  directory is unmodified XZ Embedded (see ../README.md and UPSTREAM-SHA256SUMS).

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef XZ_CONFIG_H
#define XZ_CONFIG_H

#define XZ_DEC_SINGLE

#include <stdbool.h>
#include "xz.h"

void  *XzEdk2Alloc (size_t Size);
void  XzEdk2Free (void *Ptr);
void  *XzEdk2Copy (void *Dst, const void *Src, size_t Size);
void  XzEdk2Zero (void *Buf, size_t Size);

#define kmalloc_obj(type)    XzEdk2Alloc (sizeof (type))
#define kfree(ptr)           XzEdk2Free (ptr)
#define vmalloc(size)        XzEdk2Alloc (size)
#define vfree(ptr)           XzEdk2Free (ptr)
#define memcpy(dst, src, n)  XzEdk2Copy (dst, src, n)
#define memmove(dst, src, n) XzEdk2Copy (dst, src, n)   /* CopyMem handles overlap */
#define memzero(buf, n)      XzEdk2Zero (buf, n)

#ifndef min
#define min(x, y)  ((x) < (y) ? (x) : (y))
#endif

#ifndef fallthrough
#define fallthrough  __attribute__((__fallthrough__))
#endif

#ifndef __always_inline
#define __always_inline  inline __attribute__((__always_inline__))
#endif

static inline uint32_t
get_unaligned_le32 (const uint8_t *buf)
{
  return (uint32_t)buf[0] | ((uint32_t)buf[1] << 8) | ((uint32_t)buf[2] << 16) | ((uint32_t)buf[3] << 24);
}

#define get_le32  get_unaligned_le32

#endif
