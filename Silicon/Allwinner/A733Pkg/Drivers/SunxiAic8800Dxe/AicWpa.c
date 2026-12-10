// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  WPA2-PSK for the AIC8800D80 driver: the chip hands EAPOL to the host, so the host derives the keys and runs the
  4-way handshake and the group key handshake (AKM 00-0F-AC:2, key descriptor version 2: HMAC-SHA1 MIC, AES key
  wrap). Crypto on BaseCryptLib: HMAC-SHA1 built on its SHA-1, PBKDF2 via Pkcs5HashPassword, RFC 3394 unwrap on
  one-block AES-CBC with a zero IV. Known-answer tests run once before the first use.

  Keys are kept only in module memory, are wiped on disconnect, and are never logged.
**/

#include "Aic8800Dxe.h"

#define KI_VER_MASK  0x0007
#define KI_PAIRWISE  0x0008
#define KI_INSTALL   0x0040
#define KI_ACK       0x0080
#define KI_MIC       0x0100
#define KI_SECURE    0x0200
#define KI_ENCDATA   0x1000

STATIC CONST UINT8  mRsnIe[22] = {     // must equal the IE sent in SM_CONNECT (AicJoin)
  0x30, 20, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 2, 0, 0
};

STATIC VOID     *mSha1Ctx;
STATIC VOID     *mAesCtx;
STATIC BOOLEAN  mCryptoOk;
STATIC UINT8    mPmk[32];
STATIC UINT8    mPtk[48];             // KCK, KEK, TK
STATIC UINT8    mANonce[32];
STATIC UINT8    mSNonce[32];
STATIC UINT8    mReplay[8];
STATIC UINT8    mGtk[32];
STATIC UINT8    mGtkLen;
STATIC UINT8    mGtkIdx;
STATIC BOOLEAN  mRekeyPending;
STATIC UINTN    mState;               // 0 waiting for M1, 1 sent M2, 2 keys ready, 9 failed
STATIC UINT8    mPending[512];        // an EAPOL frame that arrived before the association event
STATIC UINTN    mPendingLen;

STATIC VOID
HmacSha1 (
  IN  CONST UINT8  *Key,
  IN  UINTN        KeyLen,
  IN  CONST UINT8  *Data,
  IN  UINTN        DataLen,
  OUT UINT8        *Out
  )
{
  UINT8  K[64];
  UINT8  Inner[20];
  UINTN  I;

  ZeroMem (K, sizeof (K));
  if (KeyLen > 64) {
    Sha1HashAll (Key, KeyLen, K);
  } else {
    CopyMem (K, Key, KeyLen);
  }

  for (I = 0; I < 64; I++) {
    K[I] ^= 0x36;
  }

  Sha1Init (mSha1Ctx);
  Sha1Update (mSha1Ctx, K, 64);
  Sha1Update (mSha1Ctx, Data, DataLen);
  Sha1Final (mSha1Ctx, Inner);
  for (I = 0; I < 64; I++) {
    K[I] ^= 0x36 ^ 0x5C;
  }

  Sha1Init (mSha1Ctx);
  Sha1Update (mSha1Ctx, K, 64);
  Sha1Update (mSha1Ctx, Inner, 20);
  Sha1Final (mSha1Ctx, Out);
  ZeroMem (K, sizeof (K));
  ZeroMem (Inner, sizeof (Inner));
}

STATIC VOID
DerivePtk (
  IN  CONST UINT8  *Pmk,
  IN  CONST UINT8  *Aa,
  IN  CONST UINT8  *Spa,
  IN  CONST UINT8  *ANonce,
  IN  CONST UINT8  *SNonce,
  OUT UINT8        *Ptk
  )
{
  UINT8  In[100];
  UINT8  D[20];
  UINTN  C;
  UINTN  Done;

  CopyMem (In, "Pairwise key expansion", 22);
  In[22] = 0;
  CopyMem (In + 23, (CompareMem (Aa, Spa, 6) < 0) ? Aa : Spa, 6);
  CopyMem (In + 29, (CompareMem (Aa, Spa, 6) < 0) ? Spa : Aa, 6);
  CopyMem (In + 35, (CompareMem (ANonce, SNonce, 32) < 0) ? ANonce : SNonce, 32);
  CopyMem (In + 67, (CompareMem (ANonce, SNonce, 32) < 0) ? SNonce : ANonce, 32);
  for (C = 0, Done = 0; Done < 48; C++) {
    In[99] = (UINT8)C;
    HmacSha1 (Pmk, 32, In, sizeof (In), D);
    CopyMem (Ptk + Done, D, MIN (20, 48 - Done));
    Done += MIN (20, 48 - Done);
  }

  ZeroMem (D, sizeof (D));
  ZeroMem (In, sizeof (In));
}

STATIC BOOLEAN
AesKeyUnwrap (
  IN  CONST UINT8  *Kek,
  IN  CONST UINT8  *In,
  IN  UINTN        InLen,
  OUT UINT8        *Out
  )
{
  UINT8   A[8];
  UINT8   B[16];
  UINT8   Dec[16];
  UINT8   Iv[16];
  UINTN   N;
  INTN    J;
  UINTN   I;
  UINT64  T;
  UINTN   K;

  if ((InLen < 24) || ((InLen % 8) != 0) || !AesInit (mAesCtx, Kek, 128)) {
    return FALSE;
  }

  N = InLen / 8 - 1;
  CopyMem (A, In, 8);
  CopyMem (Out, In + 8, N * 8);
  ZeroMem (Iv, sizeof (Iv));
  for (J = 5; J >= 0; J--) {
    for (I = N; I >= 1; I--) {
      T = (UINT64)N * (UINT64)J + I;
      for (K = 0; K < 8; K++) {
        B[K] = A[K] ^ (UINT8)(T >> (8 * (7 - K)));
      }

      CopyMem (B + 8, Out + (I - 1) * 8, 8);
      if (!AesCbcDecrypt (mAesCtx, B, 16, Iv, Dec)) {
        return FALSE;
      }

      CopyMem (A, Dec, 8);
      CopyMem (Out + (I - 1) * 8, Dec + 8, 8);
    }
  }

  ZeroMem (B, sizeof (B));
  ZeroMem (Dec, sizeof (Dec));
  for (K = 0; K < 8; K++) {
    if (A[K] != 0xA6) {
      return FALSE;
    }
  }

  return TRUE;
}

STATIC BOOLEAN
HexEq (
  IN CONST UINT8  *Got,
  IN CONST CHAR8  *Hex,
  IN UINTN        Len
  )
{
  UINTN  I;
  UINTN  H;
  UINT8  V;
  CHAR8  C;

  for (I = 0; I < Len; I++) {
    V = 0;
    for (H = 0; H < 2; H++) {
      C = Hex[2 * I + H];
      V = (UINT8)((V << 4) | ((C <= '9') ? (C - '0') : ((C | 0x20) - 'a' + 10)));
    }

    if (Got[I] != V) {
      return FALSE;
    }
  }

  return TRUE;
}

/**
  Allocate the hash/cipher contexts and run the known-answer tests: HMAC-SHA1 (RFC 2202 case 1), PBKDF2-SHA1 (the
  802.11 "password"/"IEEE" vector), the PTK PRF (aic8800 crate vector), RFC 3394 unwrap (section 4.1).
**/
BOOLEAN
AicCryptoInit (
  VOID
  )
{
  UINT8               Key[20];
  UINT8               Out[48];
  UINT8               Pmk[32];
  UINT8               Aa[6]  = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x55 };
  UINT8               Spa[6] = { 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB };
  UINT8               An[32];
  UINT8               Sn[32];
  UINTN               I;
  BOOLEAN             Ok;
  STATIC CONST UINT8  Kek[16]     = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
  STATIC CONST UINT8  Wrapped[24] = {
    0x1F, 0xA6, 0x8B, 0x0A, 0x81, 0x12, 0xB4, 0x47, 0xAE, 0xF3, 0x4B, 0xD8,
    0xFB, 0x5A, 0x7B, 0x82, 0x9D, 0x3E, 0x86, 0x23, 0x71, 0xD2, 0xCF, 0xE5
  };

  if (mCryptoOk) {
    return TRUE;
  }

  if (mSha1Ctx == NULL) {
    mSha1Ctx = AllocatePool (Sha1GetContextSize ());
    mAesCtx  = AllocatePool (AesGetContextSize ());
  }

  if ((mSha1Ctx == NULL) || (mAesCtx == NULL)) {
    return FALSE;
  }

  SetMem (Key, sizeof (Key), 0x0B);
  HmacSha1 (Key, 20, (CONST UINT8 *)"Hi There", 8, Out);
  Ok = HexEq (Out, "b617318655057264e28bc0b6fb378c8ef146be00", 20);
  Ok = Ok && Pkcs5HashPassword (8, "password", 4, (CONST UINT8 *)"IEEE", 4096, SHA1_DIGEST_SIZE, 32, Pmk) &&
       HexEq (Pmk, "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e", 32);
  for (I = 0; I < 32; I++) {
    An[I] = (UINT8)I;
    Sn[I] = (UINT8)(I + 32);
  }

  DerivePtk (Pmk, Aa, Spa, An, Sn, Out);
  Ok = Ok && HexEq (Out, "85c98eca56145629359ac8830bb66a59c5562d473fddcb4eee9ce4de54e1cb1a12cdd4448325c84079abcd76b1b89f8f", 48);
  Ok = Ok && AesKeyUnwrap (Kek, Wrapped, sizeof (Wrapped), Out) && HexEq (Out, "00112233445566778899aabbccddeeff", 16);
  DEBUG ((DEBUG_ERROR, "Aic8800: crypto self-test %a\n", Ok ? "passed" : "FAILED"));
  mCryptoOk = Ok;
  return Ok;
}

BOOLEAN
AicDerivePmk (
  IN  CONST CHAR8  *Passphrase,
  IN  CONST CHAR8  *Ssid,
  OUT UINT8        *Pmk
  )
{
  UINTN  Len;

  Len = AsciiStrLen (Passphrase);
  if ((Len < 8) || (Len > 63) || !AicCryptoInit ()) {
    return FALSE;
  }

  return Pkcs5HashPassword (Len, Passphrase, AsciiStrLen (Ssid), (CONST UINT8 *)Ssid, 4096, SHA1_DIGEST_SIZE, 32, Pmk);
}

STATIC VOID
NewSNonce (
  VOID
  )
{
  EFI_RNG_PROTOCOL  *Rng;
  UINT64            Seed[4];

  if (!EFI_ERROR (gBS->LocateProtocol (&gEfiRngProtocolGuid, NULL, (VOID **)&Rng)) &&
      !EFI_ERROR (Rng->GetRNG (Rng, NULL, sizeof (mSNonce), mSNonce))) {
    return;
  }

  Seed[0] = GetPerformanceCounter ();
  Seed[1] = (UINT64)(UINTN)&Seed;
  Seed[2] = GetPerformanceCounter () * 0x9E3779B97F4A7C15ULL;
  Seed[3] = ReadUnaligned64 ((UINT64 *)gAicMac);
  Sha1HashAll (Seed, sizeof (Seed), mSNonce);
  Seed[0] ^= GetPerformanceCounter ();
  Sha1HashAll (Seed, sizeof (Seed), mSNonce + 12);
  ZeroMem (Seed, sizeof (Seed));
}

VOID
AicWpaStart (
  IN CONST UINT8  *Pmk
  )
{
  CopyMem (mPmk, Pmk, 32);
  ZeroMem (mPtk, sizeof (mPtk));
  ZeroMem (mReplay, sizeof (mReplay));
  mState        = 0;
  mPendingLen   = 0;
  mRekeyPending = FALSE;
  NewSNonce ();
}

UINTN
AicWpaState (
  VOID
  )
{
  return mState;
}

VOID
AicWpaKeys (
  OUT UINT8  *Tk,
  OUT UINT8  *Gtk,
  OUT UINT8  *GtkLen,
  OUT UINT8  *GtkIdx
  )
{
  CopyMem (Tk, mPtk + 32, 16);
  CopyMem (Gtk, mGtk, mGtkLen);
  *GtkLen = mGtkLen;
  *GtkIdx = mGtkIdx;
}

BOOLEAN
AicWpaTakeRekey (
  OUT UINT8  *Gtk,
  OUT UINT8  *GtkLen,
  OUT UINT8  *GtkIdx
  )
{
  if (!mRekeyPending) {
    return FALSE;
  }

  mRekeyPending = FALSE;
  CopyMem (Gtk, mGtk, mGtkLen);
  *GtkLen = mGtkLen;
  *GtkIdx = mGtkIdx;
  return TRUE;
}

VOID
AicWpaClear (
  VOID
  )
{
  ZeroMem (mPmk, sizeof (mPmk));
  ZeroMem (mPtk, sizeof (mPtk));
  ZeroMem (mGtk, sizeof (mGtk));
  ZeroMem (mPending, sizeof (mPending));
  mGtkLen       = 0;
  mPendingLen   = 0;
  mRekeyPending = FALSE;
  mState        = 0;
}

STATIC VOID
SendKey (
  IN UINT16       KeyInfo,
  IN CONST UINT8  *Nonce,
  IN CONST UINT8  *KeyData,
  IN UINT16       KeyDataLen
  )
{
  STATIC UINT8  Eth[14 + 99 + 64];
  UINT8         *K;
  UINT8         Mic[20];

  ZeroMem (Eth, sizeof (Eth));
  CopyMem (Eth, gAicApMac, 6);
  CopyMem (Eth + 6, gAicMac, 6);
  Eth[12] = 0x88;
  Eth[13] = 0x8E;
  K       = Eth + 14;
  K[0]    = 1;                        // EAPOL version
  K[1]    = 3;                        // EAPOL-Key
  K[2]    = (UINT8)((95 + KeyDataLen) >> 8);
  K[3]    = (UINT8)(95 + KeyDataLen);
  K[4]    = 2;                        // RSN key descriptor
  K[5]    = (UINT8)(KeyInfo >> 8);
  K[6]    = (UINT8)KeyInfo;
  CopyMem (K + 9, mReplay, 8);
  if (Nonce != NULL) {
    CopyMem (K + 17, Nonce, 32);
  }

  K[97] = (UINT8)(KeyDataLen >> 8);
  K[98] = (UINT8)KeyDataLen;
  if (KeyDataLen != 0) {
    CopyMem (K + 99, KeyData, KeyDataLen);
  }

  HmacSha1 (mPtk, 16, K, 99 + KeyDataLen, Mic);      // KCK
  CopyMem (K + 81, Mic, 16);
  AicSendEthernet (Eth, 14 + 99 + KeyDataLen);
}

//
// Check the MIC of an EAPOL-Key frame (Len bytes, MIC field zeroed in place) with the KCK.
//
STATIC BOOLEAN
MicOk (
  IN UINT8  *Pdu,
  IN UINTN  Len
  )
{
  UINT8  Got[16];
  UINT8  Mic[20];

  CopyMem (Got, Pdu + 81, 16);
  ZeroMem (Pdu + 81, 16);
  HmacSha1 (mPtk, 16, Pdu, Len, Mic);
  return (BOOLEAN)(CompareMem (Got, Mic, 16) == 0);
}

//
// Unwrap the key data with the KEK and take the GTK KDE (DD len 00-0F-AC:01 keyid/tx reserved GTK).
//
STATIC BOOLEAN
TakeGtk (
  IN CONST UINT8  *Kd,
  IN UINT16       KdLen
  )
{
  STATIC UINT8  Plain[256];
  UINTN         O;
  UINTN         Len;
  BOOLEAN       Found;

  if ((KdLen < 24) || (KdLen - 8 > sizeof (Plain)) || !AesKeyUnwrap (mPtk + 16, Kd, KdLen, Plain)) {
    return FALSE;
  }

  Found = FALSE;
  Len   = (UINTN)KdLen - 8;
  for (O = 0; O + 2 <= Len; ) {
    if (Plain[O] == 0) {
      break;                          // padding (0xDD 0x00 ... is handled as a KDE below)
    }

    if ((Plain[O] == 0xDD) && (Plain[O + 1] >= 6) && (O + 2 + Plain[O + 1] <= Len) && (Plain[O + 2] == 0x00) &&
        (Plain[O + 3] == 0x0F) && (Plain[O + 4] == 0xAC) && (Plain[O + 5] == 0x01) && (Plain[O + 1] - 6 <= 32)) {
      mGtkIdx = Plain[O + 6] & 3;
      mGtkLen = (UINT8)(Plain[O + 1] - 6);
      CopyMem (mGtk, Plain + O + 8, mGtkLen);
      Found = TRUE;
    }

    O += 2 + Plain[O + 1];
  }

  ZeroMem (Plain, sizeof (Plain));
  return Found;
}

/**
  An EAPOL frame from the access point. Message 1: derive the PTK, answer with message 2 (SNonce, our RSN IE).
  Message 3: check replay counter, ANonce and MIC, take the GTK, answer with message 4. Group message 1 (rekey):
  check, take the new GTK, answer with group message 2 and leave the key install to AicPoll.
**/
VOID
AicWpaOnEapol (
  IN CONST UINT8  *Src,
  IN UINT8        *Pdu,
  IN UINTN        Len
  )
{
  UINT16  BodyLen;
  UINT16  KeyInfo;
  UINT16  KdLen;

  if ((Len < 99) || (Pdu[1] != 3)) {
    return;
  }

  BodyLen = (UINT16)((Pdu[2] << 8) | Pdu[3]);
  if ((4 + (UINTN)BodyLen > Len) || (Pdu[4] != 2)) {
    return;
  }

  Len     = 4 + BodyLen;
  KeyInfo = (UINT16)((Pdu[5] << 8) | Pdu[6]);
  KdLen   = (UINT16)((Pdu[97] << 8) | Pdu[98]);
  if (99 + (UINTN)KdLen > Len) {
    return;
  }

  if (!gAicConnIndSeen) {
    if (Len <= sizeof (mPending)) {
      CopyMem (mPending, Pdu, Len);
      mPendingLen = Len;
    }

    return;
  }

  if ((KeyInfo & KI_VER_MASK) != 2) {
    DEBUG ((DEBUG_ERROR, "Aic8800: EAPOL-Key version %u is not supported\n", KeyInfo & KI_VER_MASK));
    mState = 9;
    return;
  }

  if ((KeyInfo & (KI_PAIRWISE | KI_ACK | KI_MIC)) == (KI_PAIRWISE | KI_ACK)) {
    if ((mState >= 1) && (CompareMem (Pdu + 9, mReplay, 8) < 0)) {
      return;                         // replay counter went backwards
    }

    if (CompareMem (Src, gAicApMac, 6) != 0) {
      CopyMem (gAicApMac, Src, 6);
    }

    CopyMem (mANonce, Pdu + 17, 32);
    CopyMem (mReplay, Pdu + 9, 8);
    DerivePtk (mPmk, gAicApMac, gAicMac, mANonce, mSNonce, mPtk);
    SendKey (2 | KI_PAIRWISE | KI_MIC, mSNonce, mRsnIe, sizeof (mRsnIe));
    mState = 1;
    return;
  }

  if ((KeyInfo & (KI_PAIRWISE | KI_ACK | KI_MIC | KI_INSTALL)) == (KI_PAIRWISE | KI_ACK | KI_MIC | KI_INSTALL)) {
    if ((mState < 1) || (CompareMem (Pdu + 9, mReplay, 8) <= 0) || (CompareMem (Pdu + 17, mANonce, 32) != 0)) {
      return;
    }

    if (!MicOk (Pdu, Len)) {
      DEBUG ((DEBUG_ERROR, "Aic8800: message 3 MIC does not verify\n"));
      mState = 9;
      return;
    }

    if (((KeyInfo & KI_ENCDATA) == 0) || !TakeGtk (Pdu + 99, KdLen)) {
      DEBUG ((DEBUG_ERROR, "Aic8800: message 3 carries no usable group key\n"));
      mState = 9;
      return;
    }

    CopyMem (mReplay, Pdu + 9, 8);
    SendKey (2 | KI_PAIRWISE | KI_MIC | KI_SECURE, NULL, NULL, 0);
    mState = 2;
    return;
  }

  if (((KeyInfo & KI_PAIRWISE) == 0) && ((KeyInfo & (KI_ACK | KI_MIC | KI_SECURE)) == (KI_ACK | KI_MIC | KI_SECURE))) {
    if ((mState != 2) || (CompareMem (Pdu + 9, mReplay, 8) <= 0) || !MicOk (Pdu, Len) ||
        ((KeyInfo & KI_ENCDATA) == 0) || !TakeGtk (Pdu + 99, KdLen)) {
      return;
    }

    CopyMem (mReplay, Pdu + 9, 8);
    SendKey (2 | KI_MIC | KI_SECURE, NULL, NULL, 0);
    mRekeyPending = TRUE;
  }
}
