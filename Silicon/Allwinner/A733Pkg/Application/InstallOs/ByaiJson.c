/** @file
  ByaiJson - small strict JSON tokenizer for the installer manifest (see ByaiJson.h).

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "ByaiJson.h"

#define ST_VALUE           0  // a value must follow (top level, after ':' or after ',' in an array)
#define ST_VALUE_OR_CLOSE  1  // just after '['
#define ST_KEY_OR_CLOSE    2  // just after '{'
#define ST_KEY             3  // after ',' in an object
#define ST_COLON           4  // after a key
#define ST_COMMA_OR_CLOSE  5  // after a complete value inside a container
#define ST_DONE            6  // top-level value complete

STATIC
BOOLEAN
IsWs (
  IN CHAR8  C
  )
{
  return (BOOLEAN)((C == ' ') || (C == '\t') || (C == '\n') || (C == '\r'));
}

STATIC
BOOLEAN
IsDigit (
  IN CHAR8  C
  )
{
  return (BOOLEAN)((C >= '0') && (C <= '9'));
}

STATIC
BOOLEAN
IsHex (
  IN CHAR8  C
  )
{
  return (BOOLEAN)(IsDigit (C) || ((C >= 'a') && (C <= 'f')) || ((C >= 'A') && (C <= 'F')));
}

STATIC
BOOLEAN
SameBytes (
  IN CONST CHAR8  *A,
  IN CONST CHAR8  *B,
  IN UINTN        N
  )
{
  UINTN  I;

  for (I = 0; I < N; I++) {
    if (A[I] != B[I]) {
      return FALSE;
    }
  }

  return TRUE;
}

STATIC
UINTN
CStrLen (
  IN CONST CHAR8  *S
  )
{
  UINTN  N;

  for (N = 0; S[N] != '\0'; N++) {
  }

  return N;
}

/**
  JSON number grammar: -?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?  or true/false/null.
**/
STATIC
BOOLEAN
ValidPrimitive (
  IN CONST CHAR8  *P,
  IN UINTN        N
  )
{
  UINTN  I;

  if (((N == 4) && SameBytes (P, "true", 4)) || ((N == 5) && SameBytes (P, "false", 5)) || ((N == 4) && SameBytes (P, "null", 4))) {
    return TRUE;
  }

  I = 0;
  if ((I < N) && (P[I] == '-')) {
    I++;
  }

  if (I >= N) {
    return FALSE;
  }

  if (P[I] == '0') {
    I++;
  } else if ((P[I] >= '1') && (P[I] <= '9')) {
    while ((I < N) && IsDigit (P[I])) {
      I++;
    }
  } else {
    return FALSE;
  }

  if ((I < N) && (P[I] == '.')) {
    I++;
    if ((I >= N) || !IsDigit (P[I])) {
      return FALSE;
    }

    while ((I < N) && IsDigit (P[I])) {
      I++;
    }
  }

  if ((I < N) && ((P[I] == 'e') || (P[I] == 'E'))) {
    I++;
    if ((I < N) && ((P[I] == '+') || (P[I] == '-'))) {
      I++;
    }

    if ((I >= N) || !IsDigit (P[I])) {
      return FALSE;
    }

    while ((I < N) && IsDigit (P[I])) {
      I++;
    }
  }

  return (BOOLEAN)(I == N);
}

INTN
ByaiJsonParse (
  IN  CONST CHAR8      *Js,
  IN  UINTN            Len,
  OUT BYAI_JSON_TOKEN  *Tokens,
  IN  UINTN            MaxTokens
  )
{
  INT32    Stack[BYAI_JSON_MAX_DEPTH];
  INTN     Depth;
  INTN     Count;
  UINTN    Pos;
  UINTN    Start;
  UINT8    State;
  CHAR8    C;
  CHAR8    E;
  BOOLEAN  IsKey;
  INT32    Parent;
  UINTN    H;

  if ((Js == NULL) || (Tokens == NULL) || (Len > 0x7FFFFFF0)) {
    return BYAI_JSON_ERR_INVALID;
  }

  Depth = 0;
  Count = 0;
  State = ST_VALUE;

  for (Pos = 0; Pos < Len; Pos++) {
    C = Js[Pos];
    if (IsWs (C)) {
      continue;
    }

    if (State == ST_DONE) {
      return BYAI_JSON_ERR_INVALID;     // trailing garbage
    }

    Parent = (Depth > 0) ? Stack[Depth - 1] : -1;

    switch (C) {
      case '{':
      case '[':
        if ((State != ST_VALUE) && (State != ST_VALUE_OR_CLOSE)) {
          return BYAI_JSON_ERR_INVALID;
        }

        if (Depth >= BYAI_JSON_MAX_DEPTH) {
          return BYAI_JSON_ERR_DEPTH;
        }

        if ((UINTN)Count >= MaxTokens) {
          return BYAI_JSON_ERR_NOMEM;
        }

        if ((Parent >= 0) && (Tokens[Parent].Type == ByaiJsonArray)) {
          Tokens[Parent].Size++;
        }

        Tokens[Count].Type   = (C == '{') ? ByaiJsonObject : ByaiJsonArray;
        Tokens[Count].Start  = (INT32)Pos;
        Tokens[Count].End    = -1;
        Tokens[Count].Size   = 0;
        Tokens[Count].Parent = Parent;
        Stack[Depth++]       = (INT32)Count;
        Count++;
        State = (C == '{') ? ST_KEY_OR_CLOSE : ST_VALUE_OR_CLOSE;
        break;

      case '}':
      case ']':
        if (Depth == 0) {
          return BYAI_JSON_ERR_INVALID;
        }

        if ((C == '}') ? (Tokens[Parent].Type != ByaiJsonObject) : (Tokens[Parent].Type != ByaiJsonArray)) {
          return BYAI_JSON_ERR_INVALID;
        }

        if (!((State == ST_COMMA_OR_CLOSE) ||
              ((C == '}') && (State == ST_KEY_OR_CLOSE)) ||
              ((C == ']') && (State == ST_VALUE_OR_CLOSE))))
        {
          return BYAI_JSON_ERR_INVALID;
        }

        Tokens[Parent].End = (INT32)(Pos + 1);
        Depth--;
        State = (Depth > 0) ? ST_COMMA_OR_CLOSE : ST_DONE;
        break;

      case ':':
        if (State != ST_COLON) {
          return BYAI_JSON_ERR_INVALID;
        }

        State = ST_VALUE;
        break;

      case ',':
        if (State != ST_COMMA_OR_CLOSE) {
          return BYAI_JSON_ERR_INVALID;
        }

        State = (Tokens[Parent].Type == ByaiJsonObject) ? ST_KEY : ST_VALUE;
        break;

      case '"':
        IsKey = (BOOLEAN)((State == ST_KEY) || (State == ST_KEY_OR_CLOSE));
        if (!IsKey && (State != ST_VALUE) && (State != ST_VALUE_OR_CLOSE)) {
          return BYAI_JSON_ERR_INVALID;
        }

        Start = Pos + 1;
        for (Pos = Start; Pos < Len; Pos++) {
          C = Js[Pos];
          if (C == '"') {
            break;
          }

          if ((UINT8)C < 0x20) {
            return BYAI_JSON_ERR_INVALID;
          }

          if (C == '\\') {
            if (++Pos >= Len) {
              return BYAI_JSON_ERR_INVALID;
            }

            E = Js[Pos];
            if (E == 'u') {
              for (H = 0; H < 4; H++) {
                if ((++Pos >= Len) || !IsHex (Js[Pos])) {
                  return BYAI_JSON_ERR_INVALID;
                }
              }
            } else if ((E != '"') && (E != '\\') && (E != '/') && (E != 'b') && (E != 'f') &&
                       (E != 'n') && (E != 'r') && (E != 't'))
            {
              return BYAI_JSON_ERR_INVALID;
            }
          }
        }

        if (Pos >= Len) {
          return BYAI_JSON_ERR_INVALID;   // unterminated string
        }

        if ((UINTN)Count >= MaxTokens) {
          return BYAI_JSON_ERR_NOMEM;
        }

        if (Parent >= 0) {
          if (IsKey || (Tokens[Parent].Type == ByaiJsonArray)) {
            Tokens[Parent].Size++;
          }
        }

        Tokens[Count].Type   = ByaiJsonString;
        Tokens[Count].Start  = (INT32)Start;
        Tokens[Count].End    = (INT32)Pos;
        Tokens[Count].Size   = 0;
        Tokens[Count].Parent = Parent;
        Count++;
        State = IsKey ? ST_COLON : ((Depth > 0) ? ST_COMMA_OR_CLOSE : ST_DONE);
        break;

      default:
        if ((State != ST_VALUE) && (State != ST_VALUE_OR_CLOSE)) {
          return BYAI_JSON_ERR_INVALID;
        }

        Start = Pos;
        while ((Pos < Len) && !IsWs (Js[Pos]) && (Js[Pos] != ',') && (Js[Pos] != ']') &&
               (Js[Pos] != '}') && (Js[Pos] != ':') && (Js[Pos] != '[') && (Js[Pos] != '{') && (Js[Pos] != '"'))
        {
          Pos++;
        }

        if (!ValidPrimitive (Js + Start, Pos - Start)) {
          return BYAI_JSON_ERR_INVALID;
        }

        if ((UINTN)Count >= MaxTokens) {
          return BYAI_JSON_ERR_NOMEM;
        }

        if ((Parent >= 0) && (Tokens[Parent].Type == ByaiJsonArray)) {
          Tokens[Parent].Size++;
        }

        Tokens[Count].Type   = ByaiJsonPrimitive;
        Tokens[Count].Start  = (INT32)Start;
        Tokens[Count].End    = (INT32)Pos;
        Tokens[Count].Size   = 0;
        Tokens[Count].Parent = Parent;
        Count++;
        Pos--;                              // the for loop steps past the primitive's last byte
        State = (Depth > 0) ? ST_COMMA_OR_CLOSE : ST_DONE;
        break;
    }
  }

  return (State == ST_DONE) ? Count : BYAI_JSON_ERR_INVALID;
}

INTN
ByaiJsonSkip (
  IN CONST BYAI_JSON_TOKEN  *Tokens,
  IN INTN                   Count,
  IN INTN                   Index
  )
{
  INTN  J;

  if ((Index < 0) || (Index >= Count)) {
    return Count;
  }

  J = Index + 1;
  if ((Tokens[Index].Type == ByaiJsonObject) || (Tokens[Index].Type == ByaiJsonArray)) {
    while ((J < Count) && (Tokens[J].Start < Tokens[Index].End)) {
      J++;
    }
  }

  return J;
}

BOOLEAN
ByaiJsonStrEq (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tokens,
  IN INTN                   Index,
  IN CONST CHAR8            *S
  )
{
  UINTN  N;
  UINTN  I;

  if (Tokens[Index].Type != ByaiJsonString) {
    return FALSE;
  }

  N = CStrLen (S);
  if ((UINTN)(Tokens[Index].End - Tokens[Index].Start) != N) {
    return FALSE;
  }

  for (I = 0; I < N; I++) {
    if (Js[Tokens[Index].Start + I] == '\\') {
      return FALSE;
    }
  }

  return SameBytes (Js + Tokens[Index].Start, S, N);
}

INTN
ByaiJsonObjectGet (
  IN CONST CHAR8            *Js,
  IN CONST BYAI_JSON_TOKEN  *Tokens,
  IN INTN                   Count,
  IN INTN                   Obj,
  IN CONST CHAR8            *Key
  )
{
  INTN  I;
  INTN  K;

  if ((Obj < 0) || (Obj >= Count) || (Tokens[Obj].Type != ByaiJsonObject)) {
    return -1;
  }

  I = Obj + 1;
  for (K = 0; K < Tokens[Obj].Size; K++) {
    if (I + 1 >= Count) {
      return -1;
    }

    if (ByaiJsonStrEq (Js, Tokens, I, Key)) {
      return I + 1;
    }

    I = ByaiJsonSkip (Tokens, Count, I + 1);
  }

  return -1;
}

INTN
ByaiJsonArrayGet (
  IN CONST BYAI_JSON_TOKEN  *Tokens,
  IN INTN                   Count,
  IN INTN                   Arr,
  IN INTN                   Nth
  )
{
  INTN  I;
  INTN  K;

  if ((Arr < 0) || (Arr >= Count) || (Tokens[Arr].Type != ByaiJsonArray) || (Nth < 0) || (Nth >= Tokens[Arr].Size)) {
    return -1;
  }

  I = Arr + 1;
  for (K = 0; K < Nth; K++) {
    I = ByaiJsonSkip (Tokens, Count, I);
  }

  return (I < Count) ? I : -1;
}

BOOLEAN
ByaiJsonToU64 (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tokens,
  IN  INTN                   Index,
  OUT UINT64                 *Value
  )
{
  INT32   I;
  UINT64  V;
  UINT64  D;

  if (Tokens[Index].Type != ByaiJsonPrimitive) {
    return FALSE;
  }

  V = 0;
  for (I = Tokens[Index].Start; I < Tokens[Index].End; I++) {
    if (!IsDigit (Js[I])) {
      return FALSE;                         // sign, fraction, exponent, true/false/null
    }

    D = (UINT64)(Js[I] - '0');
    if (V > (0xFFFFFFFFFFFFFFFFULL - D) / 10) {
      return FALSE;
    }

    V = V * 10 + D;
  }

  *Value = V;
  return TRUE;
}

BOOLEAN
ByaiJsonCopyString (
  IN  CONST CHAR8            *Js,
  IN  CONST BYAI_JSON_TOKEN  *Tokens,
  IN  INTN                   Index,
  OUT CHAR8                  *Out,
  IN  UINTN                  OutSize
  )
{
  INT32  I;
  UINTN  O;
  CHAR8  C;

  if ((Tokens[Index].Type != ByaiJsonString) || (OutSize == 0)) {
    return FALSE;
  }

  O = 0;
  for (I = Tokens[Index].Start; I < Tokens[Index].End; I++) {
    C = Js[I];
    if (C == '\\') {
      I++;
      switch (Js[I]) {
        case 'b': C = '\b';
          break;
        case 'f': C = '\f';
          break;
        case 'n': C = '\n';
          break;
        case 'r': C = '\r';
          break;
        case 't': C = '\t';
          break;
        case 'u':
          C  = '?';
          I += 4;
          break;
        default:  C = Js[I];               // \" \\ \/
          break;
      }
    }

    if (((UINT8)C < 0x20) || ((UINT8)C > 0x7E)) {
      C = '?';
    }

    if (O + 1 >= OutSize) {
      return FALSE;
    }

    Out[O++] = C;
  }

  Out[O] = '\0';
  return TRUE;
}

UINTN
ByaiJsonEscape (
  IN OUT CHAR8        *Out,
  IN     UINTN        OutSize,
  IN     UINTN        Used,
  IN     CONST CHAR8  *S
  )
{
  STATIC CONST CHAR8  Hex[] = "0123456789abcdef";
  UINTN               I;
  UINT8               C;

  for (I = 0; S[I] != '\0'; I++) {
    C = (UINT8)S[I];
    if ((C == '"') || (C == '\\')) {
      if (Used + 2 >= OutSize) {
        return (UINTN)-1;
      }

      Out[Used++] = '\\';
      Out[Used++] = (CHAR8)C;
    } else if (C < 0x20) {
      if (Used + 6 >= OutSize) {
        return (UINTN)-1;
      }

      Out[Used++] = '\\';
      Out[Used++] = 'u';
      Out[Used++] = '0';
      Out[Used++] = '0';
      Out[Used++] = Hex[C >> 4];
      Out[Used++] = Hex[C & 0xF];
    } else {
      if (Used + 1 >= OutSize) {
        return (UINTN)-1;
      }

      Out[Used++] = (C > 0x7E) ? '?' : (CHAR8)C;
    }
  }

  Out[Used] = '\0';
  return Used;
}
