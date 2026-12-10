// Copyright (c) 2026, by-ai-for-ai. SPDX-License-Identifier: BSD-2-Clause-Patent
/** @file
  A733 Wi-Fi: a small protocol for the firmware's own screens (the OS installer) to list networks and join one.
  Installed by a board's Wi-Fi driver (Orange Pi Zero 3W: SunxiAic8800Dxe) when the board has a supported chip.

  The first Scan() or Connect() powers the chip up and loads its firmware from \aicfw\ on any FAT volume; after
  that the driver also installs EFI_SIMPLE_NETWORK_PROTOCOL on a network handle (GetStatus returns it) and connects
  the network stack to it. Mode->MediaPresent turns TRUE only once a network is joined and its keys are in place,
  so DHCP and HTTP then run over Wi-Fi exactly as over Ethernet.

  The passphrase is used to derive the key and is not kept or logged.
**/

#ifndef A733_WIFI_H_
#define A733_WIFI_H_

#define A733_WIFI_PROTOCOL_GUID \
  { 0x5e2a9c41, 0x7b3d, 0x4f08, { 0x9a, 0x61, 0xa7, 0x33, 0x0d, 0x0c, 0x00, 0x02 } }

typedef struct _A733_WIFI_PROTOCOL  A733_WIFI_PROTOCOL;

#define A733_WIFI_SECURITY_OPEN         0   ///< no encryption
#define A733_WIFI_SECURITY_WPA2_PSK     1   ///< WPA2 personal (also WPA2/WPA3 transition networks)
#define A733_WIFI_SECURITY_UNSUPPORTED  2   ///< WPA3-only, enterprise, WEP or TKIP-only: cannot be joined

typedef struct {
  CHAR8   Ssid[33];        ///< NUL-terminated; hidden networks are not listed
  INT8    Rssi;            ///< dBm of the strongest access point seen for this name
  UINT16  FreqMhz;         ///< its channel
  UINT8   Bssid[6];
  UINT8   Security;        ///< A733_WIFI_SECURITY_*
} A733_WIFI_NETWORK;

/**
  Scan 2.4 GHz and 5 GHz. One entry per network name (the strongest access point), strongest first.

  @param[out]    List   Caller's array.
  @param[in,out] Count  In: entries in List. Out: entries filled.
**/
typedef
EFI_STATUS
(EFIAPI *A733_WIFI_SCAN)(
  IN     A733_WIFI_PROTOCOL  *This,
  OUT    A733_WIFI_NETWORK   *List,
  IN OUT UINTN               *Count
  );

/**
  Join a network. Give Passphrase (8 to 63 characters) for WPA2, or Pmk (the 32-byte key), or neither for an open
  network.

  @retval EFI_SUCCESS        Joined; the network handle's MediaPresent is TRUE.
  @retval EFI_NOT_FOUND      No access point with that name was seen.
  @retval EFI_UNSUPPORTED    The network's security cannot be used (A733_WIFI_SECURITY_UNSUPPORTED).
  @retval EFI_ACCESS_DENIED  The access point rejected the key: wrong passphrase.
  @retval EFI_TIMEOUT        No answer from the access point.
**/
typedef
EFI_STATUS
(EFIAPI *A733_WIFI_CONNECT)(
  IN A733_WIFI_PROTOCOL  *This,
  IN CONST CHAR8         *Ssid,
  IN CONST CHAR8         *Passphrase  OPTIONAL,
  IN CONST UINT8         *Pmk         OPTIONAL
  );

typedef
EFI_STATUS
(EFIAPI *A733_WIFI_DISCONNECT)(
  IN A733_WIFI_PROTOCOL  *This
  );

/**
  @param[out] Connected  TRUE while joined (keys in place, link up).
  @param[out] NicHandle  The handle carrying EFI_SIMPLE_NETWORK_PROTOCOL, or NULL before the chip is up. Optional.
  @param[out] Ssid       33 bytes: the joined network's name, or "". Optional.
**/
typedef
EFI_STATUS
(EFIAPI *A733_WIFI_GET_STATUS)(
  IN  A733_WIFI_PROTOCOL  *This,
  OUT BOOLEAN             *Connected,
  OUT EFI_HANDLE          *NicHandle  OPTIONAL,
  OUT CHAR8               *Ssid       OPTIONAL
  );

struct _A733_WIFI_PROTOCOL {
  UINT64                Revision;     ///< 1
  A733_WIFI_SCAN        Scan;
  A733_WIFI_CONNECT     Connect;
  A733_WIFI_DISCONNECT  Disconnect;
  A733_WIFI_GET_STATUS  GetStatus;
};

extern EFI_GUID  gA733WifiProtocolGuid;

#endif
