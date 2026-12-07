/** @file
  A733TestRngDxe - TEST-ONLY EFI_RNG_PROTOCOL so the NetworkPkg stack loads (DxeNetLib depends on EFI_RNG_PROTOCOL)
  until the A733 crypto-engine TRNG driver exists.

  It offers one algorithm, gEdkiiRngAlgorithmUnSafe (timer jitter via RngLib), and also answers the default (NULL)
  request, because NetLib asks for the default when PcdEnforceSecureRngAlgorithms is FALSE. It refuses
  EFI_RNG_ALGORITHM_RAW and everything else. (The stock RngDxe sends RAW to the null ARM TRNG library, which ASSERTs
  in DEBUG builds: that halted the Linux hand-off.) CAVEAT: Linux's EFI stub falls back from RAW to the default, so a
  kernel booted from a TEST build gets a weak seed. Built only with -D A733_TEST_TIMER_RNG=TRUE; never released.

  Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
**/

#include <Uefi.h>
#include <Library/BaseMemoryLib.h>
#include <Library/DebugLib.h>
#include <Library/RngLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/Rng.h>

extern EFI_GUID  gEdkiiRngAlgorithmUnSafe;

STATIC
EFI_STATUS
EFIAPI
TestRngGetInfo (
  IN     EFI_RNG_PROTOCOL   *This,
  IN OUT UINTN              *RNGAlgorithmListSize,
  OUT    EFI_RNG_ALGORITHM  *RNGAlgorithmList
  )
{
  if ((This == NULL) || (RNGAlgorithmListSize == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  if (*RNGAlgorithmListSize < sizeof (EFI_RNG_ALGORITHM)) {
    *RNGAlgorithmListSize = sizeof (EFI_RNG_ALGORITHM);
    return EFI_BUFFER_TOO_SMALL;
  }
  if (RNGAlgorithmList == NULL) {
    return EFI_INVALID_PARAMETER;
  }
  *RNGAlgorithmListSize = sizeof (EFI_RNG_ALGORITHM);
  CopyGuid (RNGAlgorithmList, &gEdkiiRngAlgorithmUnSafe);
  return EFI_SUCCESS;
}

STATIC
EFI_STATUS
EFIAPI
TestRngGetRng (
  IN EFI_RNG_PROTOCOL   *This,
  IN EFI_RNG_ALGORITHM  *RNGAlgorithm  OPTIONAL,
  IN UINTN              RNGValueLength,
  OUT UINT8             *RNGValue
  )
{
  UINT64  Value;
  UINTN   Chunk;

  if ((This == NULL) || (RNGValueLength == 0) || (RNGValue == NULL)) {
    return EFI_INVALID_PARAMETER;
  }
  // The explicitly-unsafe algorithm or the default; never RAW (callers asking for RAW expect true entropy).
  if ((RNGAlgorithm != NULL) && !CompareGuid (RNGAlgorithm, &gEdkiiRngAlgorithmUnSafe)) {
    return EFI_UNSUPPORTED;
  }
  while (RNGValueLength > 0) {
    if (!GetRandomNumber64 (&Value)) {
      return EFI_DEVICE_ERROR;
    }
    Chunk = RNGValueLength < sizeof (Value) ? RNGValueLength : sizeof (Value);
    CopyMem (RNGValue, &Value, Chunk);
    RNGValue       += Chunk;
    RNGValueLength -= Chunk;
  }
  return EFI_SUCCESS;
}

STATIC EFI_RNG_PROTOCOL  mTestRng = { TestRngGetInfo, TestRngGetRng };

EFI_STATUS
EFIAPI
A733TestRngDxeInitialize (
  IN EFI_HANDLE        ImageHandle,
  IN EFI_SYSTEM_TABLE  *SystemTable
  )
{
  DEBUG ((DEBUG_ERROR, "A733TestRng: TEST-ONLY timer-jitter RNG (UnSafe/default, no RAW) - not for release\n"));
  return gBS->InstallMultipleProtocolInterfaces (&ImageHandle, &gEfiRngProtocolGuid, &mTestRng, NULL);
}
