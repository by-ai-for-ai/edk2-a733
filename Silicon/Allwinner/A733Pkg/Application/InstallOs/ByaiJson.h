/** @file
  ByaiJson - small strict JSON tokenizer for the installer manifest.

  Produces a flat token array (object/array/string/primitive with byte offsets
  into the input), so no allocation and no recursion. The parser only ever runs
  on bytes whose RSA-PSS signature already verified, but it is still strict and
  bounded: string escapes are checked, nesting depth and token count are capped,
  and trailing garbage is rejected.

  Builds with EDK2 types in firmware and with BYAI_HOST_TEST on a host compiler.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#ifndef BYAI_JSON_H_
#define BYAI_JSON_H_

#ifdef BYAI_HOST_TEST
  #include <stddef.h>
  #include <stdint.h>
typedef uint8_t   UINT8;
typedef int32_t   INT32;
typedef uint32_t  UINT32;
typedef uint64_t  UINT64;
typedef int64_t   INTN;
typedef uint64_t  UINTN;
typedef char      CHAR8;
typedef UINT8     BOOLEAN;
  #define TRUE   1
  #define FALSE  0
  #define CONST  const
  #define STATIC static
  #define IN
  #define OUT
#else
  #include <Uefi.h>
#endif

#define BYAI_JSON_MAX_DEPTH  16

typedef enum {
  ByaiJsonUndefined = 0,
  ByaiJsonObject,
  ByaiJsonArray,
  ByaiJsonString,     // Start/End exclude the quotes; content still escaped
  ByaiJsonPrimitive   // number, true, false, null
} BYAI_JSON_TYPE;

typedef struct {
  UINT8    Type;
  INT32    Start;     // byte offset of the first content byte
  INT32    End;       // byte offset one past the last content byte
  INT32    Size;      // object: number of keys; array: number of elements
  INT32    Parent;    // token index, -1 for the root
} BYAI_JSON_TOKEN;

#define BYAI_JSON_ERR_NOMEM    (-1)   // more tokens than MaxTokens
#define BYAI_JSON_ERR_INVALID  (-2)   // malformed input
#define BYAI_JSON_ERR_DEPTH    (-3)   // nested deeper than BYAI_JSON_MAX_DEPTH

/**
  Tokenize Js[0..Len). Returns the number of tokens (>= 1) or a BYAI_JSON_ERR_* value.
  Exactly one top-level value is accepted, surrounded only by whitespace.
**/
INTN
ByaiJsonParse (
  IN  CONST CHAR8      *Js,
  IN  UINTN            Len,
  OUT BYAI_JSON_TOKEN  *Tokens,
  IN  UINTN            MaxTokens
  );

/** Index of the first token after the subtree rooted at Index. **/
INTN
ByaiJsonSkip (
  IN CONST BYAI_JSON_TOKEN  *Tokens,
  IN INTN                   Count,
  IN INTN                   Index
  );

/** Value token index for Key in the object at Obj, or -1. Keys are compared as raw (unescaped-free) bytes. **/
INTN
ByaiJsonObjectGet (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tokens,
  IN INTN                   Count,
  IN INTN                   Obj,
  IN CONST CHAR8            *Key
  );

/** Token index of element Nth (0-based) of the array at Arr, or -1. **/
INTN
ByaiJsonArrayGet (
  IN CONST BYAI_JSON_TOKEN  *Tokens,
  IN INTN                   Count,
  IN INTN                   Arr,
  IN INTN                   Nth
  );

/** TRUE if token Index is a string equal to S (no escapes in either). **/
BOOLEAN
ByaiJsonStrEq (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tokens,
  IN INTN                   Index,
  IN CONST CHAR8            *S
  );

/** Unsigned decimal primitive -> *Value. FALSE if not a plain non-negative integer or it overflows. **/
BOOLEAN
ByaiJsonToU64 (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tokens,
  IN  INTN                   Index,
  OUT UINT64                 *Value
  );

/**
  Copy string token Index into Out (NUL-terminated), decoding \" \\ \/ \b \f \n \r \t; \uXXXX outside
  ASCII becomes '?'. Control characters are replaced by '?'. Returns FALSE if it is not a string or
  does not fit in OutSize.
**/
BOOLEAN
ByaiJsonCopyString (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tokens,
  IN  INTN                   Index,
  OUT CHAR8                  *Out,
  IN  UINTN                  OutSize
  );

/**
  Append S to Out as JSON string content (without quotes), escaping " \ and control characters and
  replacing non-ASCII bytes with '?'. Returns the new length, or (UINTN)-1 if it would not fit.
**/
UINTN
ByaiJsonEscape (
  IN OUT CHAR8        *Out,
  IN     UINTN        OutSize,
  IN     UINTN        Used,
  IN     CONST CHAR8  *S
  );

#endif
