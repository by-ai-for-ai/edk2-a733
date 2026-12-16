/* Host shim for the few EDK2 types the pure-logic libraries use. */
#ifndef HOST_UEFI_SHIM_H_
#define HOST_UEFI_SHIM_H_
#include <stdint.h>
#include <stddef.h>
typedef uint8_t  UINT8;  typedef uint16_t UINT16; typedef uint32_t UINT32; typedef uint64_t UINT64;
typedef int64_t  INTN;   typedef uint64_t UINTN;  typedef uint8_t  CHAR8;  typedef uint8_t BOOLEAN;
typedef UINTN EFI_STATUS; typedef void VOID;
#define TRUE 1
#define FALSE 0
#define STATIC static
#define CONST const
#define IN
#define OUT
#define EFIAPI
#define EFI_SUCCESS 0
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define BIT24 (1u<<24)
#define BIT25 (1u<<25)
#define BIT26 (1u<<26)
#endif
