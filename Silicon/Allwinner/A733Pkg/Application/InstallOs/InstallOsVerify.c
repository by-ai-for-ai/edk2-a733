/** @file
  InstallOs manifest signature check.

  Scheme (must match tools/installer/sign-manifest.sh): RSA-PSS over the exact manifest
  bytes, SHA-256 digest, MGF1-SHA-256, salt length 32. The signature must be exactly
  the modulus length. Keys are built in: the release key always (InstallOsKeyRelease.h, from
  tools/installer/manifest-release-pub.pem); the development key only with -D A733_INSTALLER_DEV_KEY=TRUE.

  Copyright (c) 2026, by-ai-for-ai contributors. All rights reserved.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include "InstallOs.h"
#include <Library/BaseCryptLib.h>

#include "InstallOsKeyRelease.h"
#ifdef INSTALLOS_DEV_KEY
  #include "InstallOsKeyDev.h"
#endif

STATIC CONST INSTALLOS_KEY  mKeys[] = {
  { mRelKeyN, sizeof (mRelKeyN), mRelKeyE, sizeof (mRelKeyE), mRelKeyId, "release" },
 #ifdef INSTALLOS_DEV_KEY
  { mDevKeyN, sizeof (mDevKeyN), mDevKeyE, sizeof (mDevKeyE), mDevKeyId, "dev (not for release)" },
 #endif
  { NULL,     0,                 NULL,     0,                 NULL,      NULL                    }
};

UINTN
ManifestKeyCount (
  VOID
  )
{
  return ARRAY_SIZE (mKeys) - 1;
}

EFI_STATUS
ManifestVerify (
  IN  CONST UINT8          *Manifest,
  IN  UINTN                ManifestSize,
  IN  CONST UINT8          *Sig,
  IN  UINTN                SigSize,
  OUT CONST INSTALLOS_KEY  **KeyUsed
  )
{
  UINTN    Index;
  VOID     *Rsa;
  BOOLEAN  Ok;
  BOOLEAN  SizeMatched;

  *KeyUsed    = NULL;
  SizeMatched = FALSE;
  for (Index = 0; mKeys[Index].N != NULL; Index++) {
    if (SigSize != mKeys[Index].NSize) {
      continue;                               // a PSS signature is exactly the modulus length
    }

    SizeMatched = TRUE;
    Rsa         = RsaNew ();
    if (Rsa == NULL) {
      return EFI_OUT_OF_RESOURCES;
    }

    Ok = RsaSetKey (Rsa, RsaKeyN, mKeys[Index].N, mKeys[Index].NSize) &&
         RsaSetKey (Rsa, RsaKeyE, mKeys[Index].E, mKeys[Index].ESize) &&
         RsaPssVerify (Rsa, Manifest, ManifestSize, Sig, SigSize, SHA256_DIGEST_SIZE, SHA256_DIGEST_SIZE);
    RsaFree (Rsa);
    if (Ok) {
      *KeyUsed = &mKeys[Index];
      return EFI_SUCCESS;
    }
  }

  return SizeMatched ? EFI_SECURITY_VIOLATION : EFI_BAD_BUFFER_SIZE;
}
