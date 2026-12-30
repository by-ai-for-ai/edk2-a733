## @file
#  Radxa Cubie A7A (Allwinner A733) - FIRST BRING-UP BUILD, generated from OrangePiZero3W.dsc.
#  Differences: Cubie A7A board table (all actions off), RAM-only UEFI variables, SPI-NOR FVB left out for phase 1.
#  To be folded into a shared A733 include once the board is proven.
##
## @file
#  Orange Pi 4 Pro (Allwinner A733) Platform Description
#
#  Produces a minimal UEFI firmware image (UEFI Shell + boot manager).
#  Intended to be loaded as BL33 by TF-A on the A733.
#
#  Copyright (c) 2024, carpi-os contributors.
#  SPDX-License-Identifier: BSD-2-Clause-Patent
##

################################################################################
[Defines]
  PLATFORM_NAME           = CubieA7A
  PLATFORM_GUID           = 4a733140-a7a0-4c0b-9e2a-00d0114b54de
  PLATFORM_VERSION        = 0.1
  DSC_SPECIFICATION       = 0x0001001C
  OUTPUT_DIRECTORY        = Build/CubieA7A
  SUPPORTED_ARCHITECTURES = AARCH64
  BUILD_TARGETS           = DEBUG|RELEASE
  SKUID_IDENTIFIER        = DEFAULT
  FLASH_DEFINITION        = Platform/Radxa/CubieA7APkg/CubieA7A.fdf

  # EDK2 will be loaded at this address by TF-A (BL33 load address).
  # Must match PRELOADED_BL33_BASE in the TF-A platform makefile.
  # TODO: confirm with your TF-A a733 platform port.
  DEFINE FIRMWARE_BASE    = 0x41000000

  #
  # Network (OS installer milestones 1-2): IPv4 + DHCP + DNS + TCP + HTTP over GMAC0. No TLS/IPv6/PXE/HTTP Boot yet.
  #
  DEFINE NETWORK_SNP_ENABLE             = TRUE    # GMAC0: DwcEqosSnpDxe produces SNP itself; SnpDxe serves USB adapters (NetworkCommon UNDI)
  DEFINE NETWORK_VLAN_ENABLE            = FALSE
  DEFINE NETWORK_IP6_ENABLE             = FALSE
  DEFINE NETWORK_TLS_ENABLE             = FALSE
  DEFINE NETWORK_HTTP_ENABLE            = TRUE
  DEFINE NETWORK_HTTP_BOOT_ENABLE       = FALSE
  DEFINE NETWORK_ALLOW_HTTP_CONNECTIONS = TRUE    # trust comes from the signed manifest, not TLS (installer plan)
  DEFINE NETWORK_PXE_BOOT_ENABLE        = FALSE
  DEFINE NETWORK_ISCSI_ENABLE           = FALSE

!include NetworkPkg/NetworkDefines.dsc.inc

  #
  # RNG: the network stack needs EFI_RNG_PROTOCOL (DxeNetLib depex) and the Linux EFI stub seeds its CRNG from it.
  # Default: SunxiCeTrngDxe, the A733 crypto-engine TRNG (Raw), with PcdEnforceSecureRngAlgorithms left TRUE.
  # -D A733_TEST_TIMER_RNG=TRUE swaps in A733TestRngDxe (timer jitter, UnSafe) for bring-up only. NOT for release.
  #
!ifndef A733_TEST_TIMER_RNG
  DEFINE A733_TEST_TIMER_RNG = FALSE
!endif

  #
  # OS installer (InstallOs, docs/ports/OS-INSTALLER-PLAN.md). ON by default on the A7A:
  #   -D A733_INSTALLER=TRUE          puts InstallOs in the FV and on the boot menu ("Install an OS (network)")
  #   -D A733_INSTALLER_DEV_KEY=TRUE  also trusts the DEVELOPMENT manifest key and points at the LAN dev server.
  #                                   NEVER for released firmware.
  #
!ifndef A733_INSTALLER
  DEFINE A733_INSTALLER = TRUE      # proven on the A7A (GMAC0): network install to a USB drive, 2026-12-08
!endif
!ifndef A733_INSTALLER_DEV_KEY
  DEFINE A733_INSTALLER_DEV_KEY = FALSE
!endif

################################################################################
[BuildOptions]
  GCC:*_*_AARCH64_CC_FLAGS  = -march=armv8.2-a
  GCC:*_*_AARCH64_PLATFORM_FLAGS =

################################################################################
[LibraryClasses.common]
  DmaLib|EmbeddedPkg/Library/NonCoherentDmaLib/NonCoherentDmaLib.inf   # OhciDxe (32-bit DMA, see PcdDmaDeviceLimit)
  #
  # Platform/SoC libraries (our custom code)
  #
  SerialPortLib|Silicon/Allwinner/A733Pkg/Library/A733UartLib/A733UartLib.inf
  TimerLib|Silicon/Allwinner/A733Pkg/Library/A733TimerLib/A733TimerLib.inf
  A733GpioLib|Silicon/Allwinner/A733Pkg/Library/A733GpioLib/A733GpioLib.inf
  A733EdidLib|Platform/OrangePi/OrangePi4ProPkg/Library/A733EdidLib/A733EdidLib.inf
  A733HdmiModeLib|Platform/OrangePi/OrangePi4ProPkg/Library/A733HdmiModeLib/A733HdmiModeLib.inf
  A733BoardLib|Platform/Radxa/CubieA7APkg/Library/CubieA7ABoardLib/CubieA7ABoardLib.inf

  #
  # ARM Architecture libraries (from edk2/ArmPkg, UefiCpuPkg)
  #
  ArmLib|MdePkg/Library/ArmLib/ArmBaseLib.inf
  ArmMmuLib|UefiCpuPkg/Library/ArmMmuLib/ArmMmuBaseLib.inf
  ArmGenericTimerCounterLib|ArmPkg/Library/ArmGenericTimerPhyCounterLib/ArmGenericTimerPhyCounterLib.inf
  ArmSmcLib|MdePkg/Library/ArmSmcLib/ArmSmcLib.inf
  ArmHvcLib|ArmPkg/Library/ArmHvcLib/ArmHvcLib.inf
  CacheMaintenanceLib|ArmPkg/Library/ArmCacheMaintenanceLib/ArmCacheMaintenanceLib.inf
  DefaultExceptionHandlerLib|ArmPkg/Library/DefaultExceptionHandlerLib/DefaultExceptionHandlerLib.inf
  CpuExceptionHandlerLib|ArmPkg/Library/ArmExceptionLib/ArmExceptionLib.inf
  #
  # UEFI / PI libraries (from edk2/MdePkg, MdeModulePkg)
  #
  UefiLib|MdePkg/Library/UefiLib/UefiLib.inf
  UefiBootServicesTableLib|MdePkg/Library/UefiBootServicesTableLib/UefiBootServicesTableLib.inf
  UefiRuntimeServicesTableLib|MdePkg/Library/UefiRuntimeServicesTableLib/UefiRuntimeServicesTableLib.inf
  UefiRuntimeLib|MdePkg/Library/UefiRuntimeLib/UefiRuntimeLib.inf
  UefiDriverEntryPoint|MdePkg/Library/UefiDriverEntryPoint/UefiDriverEntryPoint.inf
  UefiApplicationEntryPoint|MdePkg/Library/UefiApplicationEntryPoint/UefiApplicationEntryPoint.inf
  DxeServicesTableLib|MdePkg/Library/DxeServicesTableLib/DxeServicesTableLib.inf
  DxeServicesLib|MdePkg/Library/DxeServicesLib/DxeServicesLib.inf
  DebugAgentLib|MdeModulePkg/Library/DebugAgentLibNull/DebugAgentLibNull.inf
  HobLib|MdePkg/Library/DxeHobLib/DxeHobLib.inf
  MemoryAllocationLib|MdePkg/Library/UefiMemoryAllocationLib/UefiMemoryAllocationLib.inf
  DevicePathLib|MdePkg/Library/UefiDevicePathLib/UefiDevicePathLib.inf
  BaseLib|MdePkg/Library/BaseLib/BaseLib.inf
  BaseMemoryLib|MdePkg/Library/BaseMemoryLibOptDxe/BaseMemoryLibOptDxe.inf
  CompilerIntrinsicsLib|MdePkg/Library/CompilerIntrinsicsLib/CompilerIntrinsicsLib.inf
  NULL|MdePkg/Library/CompilerIntrinsicsLib/CompilerIntrinsicsLib.inf
  SynchronizationLib|MdePkg/Library/BaseSynchronizationLib/BaseSynchronizationLib.inf
  PrintLib|MdePkg/Library/BasePrintLib/BasePrintLib.inf
  IoLib|MdePkg/Library/BaseIoLibIntrinsic/BaseIoLibIntrinsicArmVirt.inf
  PcdLib|MdePkg/Library/BasePcdLibNull/BasePcdLibNull.inf
  PciLib|MdePkg/Library/BasePciLibCf8/BasePciLibCf8.inf
  DebugLib|MdePkg/Library/BaseDebugLibSerialPort/BaseDebugLibSerialPort.inf
  DebugPrintErrorLevelLib|MdePkg/Library/BaseDebugPrintErrorLevelLib/BaseDebugPrintErrorLevelLib.inf
  ReportStatusCodeLib|MdePkg/Library/BaseReportStatusCodeLibNull/BaseReportStatusCodeLibNull.inf
  PeiServicesLib|MdePkg/Library/PeiServicesLib/PeiServicesLib.inf
  FdtLib|MdePkg/Library/BaseFdtLib/BaseFdtLib.inf
  StackCheckLib|MdePkg/Library/StackCheckLibNull/StackCheckLibNull.inf
  ArmTransferListLib|ArmPkg/Library/ArmTransferListLib/ArmTransferListLib.inf
  UefiDecompressLib|MdePkg/Library/BaseUefiDecompressLib/BaseUefiDecompressLib.inf
  PeCoffLib|MdePkg/Library/BasePeCoffLib/BasePeCoffLib.inf
  CacheMaintenanceLib|ArmPkg/Library/ArmCacheMaintenanceLib/ArmCacheMaintenanceLib.inf
  PeCoffExtraActionLib|MdePkg/Library/BasePeCoffExtraActionLibNull/BasePeCoffExtraActionLibNull.inf
  SafeIntLib|MdePkg/Library/BaseSafeIntLib/BaseSafeIntLib.inf
  RegisterFilterLib|MdePkg/Library/RegisterFilterLibNull/RegisterFilterLibNull.inf
  PeCoffGetEntryPointLib|MdePkg/Library/BasePeCoffGetEntryPointLib/BasePeCoffGetEntryPointLib.inf

  # DXE core
  DxeCoreEntryPoint|MdePkg/Library/DxeCoreEntryPoint/DxeCoreEntryPoint.inf
  ExtractGuidedSectionLib|MdePkg/Library/DxeExtractGuidedSectionLib/DxeExtractGuidedSectionLib.inf
  LzmaDecompressLib|MdeModulePkg/Library/LzmaCustomDecompressLib/LzmaCustomDecompressLib.inf
  HiiLib|MdeModulePkg/Library/UefiHiiLib/UefiHiiLib.inf
  UefiHiiServicesLib|MdeModulePkg/Library/UefiHiiServicesLib/UefiHiiServicesLib.inf
  PerformanceLib|MdePkg/Library/BasePerformanceLibNull/BasePerformanceLibNull.inf
  RngLib|MdePkg/Library/BaseRngLib/BaseRngLib.inf

  #
  # CryptoPkg (OpenSSL, crypto-only build): SHA-256 for TcpDxe's Hash2 dependency now, RSA-PSS manifest checks later.
  #
  IntrinsicLib|CryptoPkg/Library/IntrinsicLib/IntrinsicLib.inf
  OpensslLib|CryptoPkg/Library/OpensslLib/OpensslLibCrypto.inf
  BaseCryptLib|CryptoPkg/Library/BaseCryptLib/BaseCryptLib.inf
  XzDecodeLib|Silicon/Allwinner/A733Pkg/Library/XzDecodeLib/XzDecodeLib.inf
  ByaiGfxLib|Silicon/Allwinner/A733Pkg/Library/ByaiGfxLib/ByaiGfxLib.inf
  TimerLib|ArmPkg/Library/ArmArchTimerLib/ArmArchTimerLib.inf
  CpuExceptionHandlerLib|ArmPkg/Library/ArmExceptionLib/ArmExceptionLib.inf
  ArmLib|MdePkg/Library/ArmLib/ArmBaseLib.inf
  ArmSvcLib|MdePkg/Library/ArmSvcLib/ArmSvcLib.inf
  TimeBaseLib|EmbeddedPkg/Library/TimeBaseLib/TimeBaseLib.inf
  PciCf8Lib|MdePkg/Library/BasePciCf8Lib/BasePciCf8Lib.inf
  ImagePropertiesRecordLib|MdeModulePkg/Library/ImagePropertiesRecordLib/ImagePropertiesRecordLib.inf
  OrderedCollectionLib|MdePkg/Library/BaseOrderedCollectionRedBlackTreeLib/BaseOrderedCollectionRedBlackTreeLib.inf
  VariablePolicyHelperLib|MdeModulePkg/Library/VariablePolicyHelperLib/VariablePolicyHelperLib.inf
  CpuLib|MdePkg/Library/BaseCpuLib/BaseCpuLib.inf
  ArmMonitorLib|ArmPkg/Library/ArmMonitorLib/ArmMonitorLib.inf
  RealTimeClockLib|EmbeddedPkg/Library/VirtualRealTimeClockLib/VirtualRealTimeClockLib.inf
  UefiBootManagerLib|MdeModulePkg/Library/UefiBootManagerLib/UefiBootManagerLib.inf
  PlatformBootManagerLib|Platform/OrangePi/OrangePi4ProPkg/Library/PlatformBootManagerLib/PlatformBootManagerLib.inf
  BootLogoLib|MdeModulePkg/Library/BootLogoLib/BootLogoLib.inf
  CustomizedDisplayLib|MdeModulePkg/Library/CustomizedDisplayLib/CustomizedDisplayLib.inf
  FileHandleLib|MdePkg/Library/UefiFileHandleLib/UefiFileHandleLib.inf
  ShellLib|ShellPkg/Library/UefiShellLib/UefiShellLib.inf
!include NetworkPkg/NetworkLibs.dsc.inc
  SortLib|MdeModulePkg/Library/UefiSortLib/UefiSortLib.inf
  UefiUsbLib|MdePkg/Library/UefiUsbLib/UefiUsbLib.inf
  NonDiscoverableDeviceRegistrationLib|MdeModulePkg/Library/NonDiscoverableDeviceRegistrationLib/NonDiscoverableDeviceRegistrationLib.inf
  VariableFlashInfoLib|MdeModulePkg/Library/BaseVariableFlashInfoLib/BaseVariableFlashInfoLib.inf
  VariablePolicyLib|MdeModulePkg/Library/VariablePolicyLib/VariablePolicyLib.inf

  # Board ArmPlatformLib (our custom code, provides CPU topology callbacks)
  ArmPlatformLib|Platform/OrangePi/OrangePi4ProPkg/Library/OrangePi4ProLib/OrangePi4ProLib.inf

  # PrePi / HOB list utilities (used by ArmVirtPrePiUniCoreRelocatable)
  PrePiLib|EmbeddedPkg/Library/PrePiLib/PrePiLib.inf
  PrePiHobListPointerLib|ArmPlatformPkg/Library/PrePiHobListPointerLib/PrePiHobListPointerLib.inf

  # NVVariable
  AuthVariableLib|MdeModulePkg/Library/AuthVariableLibNull/AuthVariableLibNull.inf
  VarCheckLib|MdeModulePkg/Library/VarCheckLib/VarCheckLib.inf
  TpmMeasurementLib|MdeModulePkg/Library/TpmMeasurementLibNull/TpmMeasurementLibNull.inf

  # Security
  SecurityManagementLib|MdeModulePkg/Library/DxeSecurityManagementLib/DxeSecurityManagementLib.inf
  CapsuleLib|MdeModulePkg/Library/DxeCapsuleLibNull/DxeCapsuleLibNull.inf

[LibraryClasses.common.SEC, LibraryClasses.common.PEI_CORE, LibraryClasses.common.PEIM]
  # Override BaseMemoryLib for SEC/PEI: Opt version uses NEON dc zva which
  # faults with MMU off. Use the simple byte-by-byte version instead.
  BaseMemoryLib|MdePkg/Library/BaseMemoryLib/BaseMemoryLib.inf
  HobLib|EmbeddedPkg/Library/PrePiHobLib/PrePiHobLib.inf
  MemoryAllocationLib|EmbeddedPkg/Library/PrePiMemoryAllocationLib/PrePiMemoryAllocationLib.inf
  PcdLib|MdePkg/Library/BasePcdLibNull/BasePcdLibNull.inf
  ExtractGuidedSectionLib|EmbeddedPkg/Library/PrePiExtractGuidedSectionLib/PrePiExtractGuidedSectionLib.inf
  PlatformPeiLib|ArmPlatformPkg/PlatformPei/PlatformPeiLib.inf
  # Splits the FD so the NV shadow window is EfiRuntimeServicesData (see the lib).
  MemoryInitPeiLib|Platform/OrangePi/OrangePi4ProPkg/Library/OrangePiMemoryInitPeiLib/OrangePiMemoryInitPeiLib.inf

[LibraryClasses.common.UEFI_DRIVER, LibraryClasses.common.UEFI_APPLICATION]
  # UEFI drivers that need randomness (OpenSSL via BaseCryptLib, later TlsDxe) take it from EFI_RNG_PROTOCOL = the CE TRNG.
  RngLib|MdePkg/Library/DxeRngLib/DxeRngLib.inf

[LibraryClasses.common.DXE_CORE]
  HobLib|MdePkg/Library/DxeCoreHobLib/DxeCoreHobLib.inf
  MemoryAllocationLib|MdeModulePkg/Library/DxeCoreMemoryAllocationLib/DxeCoreMemoryAllocationLib.inf

[LibraryClasses.common.DXE_RUNTIME_DRIVER]
  # Runtime drivers must not touch the UART after ExitBootServices: its PA is
  # not mapped by the OS, so a DEBUG/ASSERT inside a runtime call (e.g. a
  # refused SetVariable) would fault. This instance goes silent at EBS.
  DebugLib|MdePkg/Library/DxeRuntimeDebugLibSerialPort/DxeRuntimeDebugLibSerialPort.inf
  VariablePolicyLib|MdeModulePkg/Library/VariablePolicyLib/VariablePolicyLibRuntimeDxe.inf

################################################################################
[PcdsFixedAtBuild.common]
!include NetworkPkg/NetworkFixedPcds.dsc.inc
  #
  # HTTP/TCP receive window. The default 2 MiB (x64 window scaling) lets a LAN server put ~1400 frames in flight;
  # the firmware stack digests ~3k frames/s, so they overran the 256-slot EQoS RX ring -> RX FIFO overflow ->
  # ~7 % retransmissions and 0.7 MB/s. 256 KiB (~181 frames) always fits the ring.
  #
  gEfiNetworkPkgTokenSpaceGuid.PcdHttpTransferBufferSize|0x40000
  gA733TokenSpaceGuid.PcdInstallOsBoardId|"cubie-a7a"
!if $(A733_INSTALLER_DEV_KEY) == TRUE
  gA733TokenSpaceGuid.PcdInstallOsManifestUrl|L"http://192.168.0.160:8088/manifest.json"   # LAN dev server
!else
  gA733TokenSpaceGuid.PcdInstallOsManifestUrl|L"http://images.by-ai-for-ai.com/os/manifest.json"   # by-ai-for-ai mirror (plain HTTP; the list is signed)
!endif
!if $(A733_TEST_TIMER_RNG) == TRUE
  gEfiMdePkgTokenSpaceGuid.PcdEnforceSecureRngAlgorithms|FALSE
!endif
  gEmbeddedTokenSpaceGuid.PcdDmaDeviceLimit|0xFFFFFFFF       # OHCI is a 32-bit bus master: DMA buffers below 4 GB
  #
  # Serial / UART (NS16550, UART0 on Orange Pi 4 Pro)
  # TODO: verify UART0 base and which UART is on the 40-pin debug header.
  #
  gEfiMdeModulePkgTokenSpaceGuid.PcdSerialRegisterBase|0x02500000
  gEfiMdeModulePkgTokenSpaceGuid.PcdSerialClockRate|24000000
  gEfiMdeModulePkgTokenSpaceGuid.PcdSerialBaudRate|115200
  gEfiMdeModulePkgTokenSpaceGuid.PcdSerialRegisterStride|4
  gEfiMdeModulePkgTokenSpaceGuid.PcdSerialUseMmio|TRUE
  gEfiMdeModulePkgTokenSpaceGuid.PcdSerialLineControl|0x03         # 8N1
  gEfiMdeModulePkgTokenSpaceGuid.PcdSerialFifoControl|0x27         # enable FIFO

  #
  # GICv3
  # TODO: verify from A733 TRM.
  #
  gArmTokenSpaceGuid.PcdGicDistributorBase|0x03400000
  gArmTokenSpaceGuid.PcdGicRedistributorsBase|0x03460000

  #
  # System Timer (frequency read from CNTFRQ_EL0 set by TF-A)
  #
  # CPU / SMP
  # A733 DynamIQ FLAT topology (confirmed from live DTB, cpu@N DTS nodes):
  #   cpu@0..@500 = A55 cores 0-5 (MPIDR Aff1=0..5, Aff0=0 each)
  #   cpu@600..@700 = A76 cores 0-1 (MPIDR Aff1=6..7, Aff0=0 each)
  # Each core is the sole member of its own Aff1 group.
  # ArmPlatformGetCorePosition returns (Aff1) = (MPIDR >> 8) & 0xFF.
  # Primary boot core is A55 core 0 (MPIDR=0x0000).
  #
  gArmTokenSpaceGuid.PcdArmPrimaryCore|0x0000            # A55 core 0 (Aff1=0, Aff0=0)
  gArmPlatformTokenSpaceGuid.PcdCoreCount|8
  gArmPlatformTokenSpaceGuid.PcdClusterCount|8            # flat DynamIQ: 1 core per Aff1

  #
  # Firmware load / memory layout
  # EDK2 occupies 64 MB starting at FIRMWARE_BASE.
  #
  gArmTokenSpaceGuid.PcdFdBaseAddress|0x41000000
  gArmTokenSpaceGuid.PcdFdSize|0x00400000                 # 4 MB
  gArmTokenSpaceGuid.PcdFvBaseAddress|0x41040000          # FV starts after 256KB header (room for DTB copy)

  #
  # DRAM passed to BDS (UEFI memory map)
  # TODO: adjust upper bound for your RAM variant (4/6/8/12 GB).
  #
  gArmTokenSpaceGuid.PcdSystemMemoryBase|0x40000000
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x40000000       # 1 GB boot window = the smallest A733 board; the rest is found and verified at boot (OrangePi4ProLib: A733DramVerifiedSize)

  #
  # Debug output level
  #
  gEfiMdePkgTokenSpaceGuid.PcdDebugPropertyMask|0x2F
  gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel|0x80000000

  #
  # BDS boot timeout (seconds). 0 = boot immediately, 0xFFFF = wait forever.
  #
  gEfiMdePkgTokenSpaceGuid.PcdPlatformBootTimeOut|5

  #
  # Firmware vendor / version strings shown on the Front Page banner and
  # in SMBIOS Type 0/1. Bumped per release; see commit log for the build
  # number that goes with the rev.
  #
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVendor|L"Radxa Cubie A7A EDK2 Port (by-ai-for-ai)"
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareVersionString|L"v1.3.0-beta.9"
  gEfiMdeModulePkgTokenSpaceGuid.PcdFirmwareReleaseDateString|L"2026-05-14"

  gEfiMdePkgTokenSpaceGuid.PcdUartDefaultBaudRate|115200
  gEfiMdePkgTokenSpaceGuid.PcdUartDefaultDataBits|8
  gEfiMdePkgTokenSpaceGuid.PcdUartDefaultParity|1
  gEfiMdePkgTokenSpaceGuid.PcdUartDefaultStopBits|1
  gEfiMdePkgTokenSpaceGuid.PcdDefaultTerminalType|0

  #
  # NV variable store (mapped into the FD; FvbServices reads/writes here)
  #
  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageVariableSize|0x40000
  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageFtwWorkingSize|0x2000
  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageFtwSpareSize|0x40000

  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageVariableBase64|0x412C0000
  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageFtwWorkingBase64|0x41300000
  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageFtwSpareBase64|0x41302000
  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageVariableBase|0x412C0000
  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageFtwWorkingBase|0x41300000
  gEfiMdeModulePkgTokenSpaceGuid.PcdFlashNvStorageFtwSpareBase|0x41302000

  gEfiMdeModulePkgTokenSpaceGuid.PcdEmuVariableNvStoreReserved|0
  # Per-variable limits (EDK2 default 1 KB is too small for shim MOK lists /
  # Secure Boot key databases). Same values as ArmVirtQemu.dsc.
  gEfiMdeModulePkgTokenSpaceGuid.PcdMaxVariableSize|0x2000
  gEfiMdeModulePkgTokenSpaceGuid.PcdMaxAuthVariableSize|0x2800
  # FALSE = real NV store on SPI-NOR via SunxiNorFvbDxe (boot-time persistence).
  gEfiMdeModulePkgTokenSpaceGuid.PcdEmuVariableNvModeEnable|FALSE  # settings are kept on the firmware SD card (SunxiSdFvbDxe); RAM-only when there is no such card

  #
  # SimpleFB GOP — passes the framebuffer programmed by the previous boot
  # stage (BSP U-Boot) through to UEFI as a GraphicsOutputProtocol.
  # The reserved DRAM region 0xF7000000-0xFFFFFFFF on the A733 holds the
  # active scanout buffer at 0xFF800000 (1024x600x32, BGRA8888, pitch 4096),
  # confirmed from /dev/fb0 / fbset under Linux.
  #
  gOrangePi4ProTokenSpaceGuid.PcdSunxiFramebufferBase|0xFE000000      # reserved by SunxiSimpleFbGopDxe (AllocateAddress)
  gOrangePi4ProTokenSpaceGuid.PcdSunxiFramebufferSize|0x00800000      # 8 MB >= 1920x1080x4
  gOrangePi4ProTokenSpaceGuid.PcdSunxiFramebufferWidth|1920
  gOrangePi4ProTokenSpaceGuid.PcdSunxiFramebufferHeight|1080
  gOrangePi4ProTokenSpaceGuid.PcdSunxiFramebufferPitch|7680
  gOrangePi4ProTokenSpaceGuid.PcdSunxiFramebufferFormat|1             # PixelBlueGreenRedReserved8BitPerColor

  #
  # PSCI: PSCI support is always on in current EDK2; SMC (not HVC) to reach TF-A BL31.
  #

################################################################################
[Components.AARCH64]
  Platform/Radxa/CubieA7APkg/Application/EthProbe/EthProbe.inf    # dev harness, not in the FD
  Platform/Radxa/CubieA7APkg/Application/CeTrngProbe/CeTrngProbe.inf  # dev harness, not in the FD
  Platform/Radxa/CubieA7APkg/Application/HttpProbe/HttpProbe.inf      # dev harness: HTTP fetch + SHA-256 into memory, not in the FD
  Silicon/Allwinner/A733Pkg/Application/ByaiMenu/ByaiMenu.inf         # graphical main menu (in the FD with the installer)
!if $(A733_INSTALLER) == TRUE
  #
  # InstallOs hashes every byte it writes and reads back (several GB): OpensslLibAccel brings OpenSSL's ARMv8
  # SHA-256 instructions, picked at run time from ID_AA64ISAR0_EL1 (CryptoPkg OpensslStub/AArch64Cap.c).
  #
!if $(A733_INSTALLER_DEV_KEY) == TRUE
  Silicon/Allwinner/A733Pkg/Application/InstallOs/InstallOs.inf {
    <LibraryClasses>
      OpensslLib|CryptoPkg/Library/OpensslLib/OpensslLibAccel.inf
    <BuildOptions>
      *_*_*_CC_FLAGS = -DINSTALLOS_DEV_KEY
  }
!else
  Silicon/Allwinner/A733Pkg/Application/InstallOs/InstallOs.inf {
    <LibraryClasses>
      OpensslLib|CryptoPkg/Library/OpensslLib/OpensslLibAccel.inf
  }
!endif
!endif
  #
  # SEC / PrePi — entry point from TF-A BL31, goes straight to DXE (no PEI).
  # ArmVirtPrePiUniCoreRelocatable is the standard EDK2 PrePi for BL33 payloads.
  #
  ArmVirtPkg/PrePi/ArmVirtPrePiUniCoreRelocatable.inf {
    <LibraryClasses>
      ExtractGuidedSectionLib|EmbeddedPkg/Library/PrePiExtractGuidedSectionLib/PrePiExtractGuidedSectionLib.inf
      NULL|MdeModulePkg/Library/LzmaCustomDecompressLib/LzmaCustomDecompressLib.inf
      PrePiLib|EmbeddedPkg/Library/PrePiLib/PrePiLib.inf
      HobLib|EmbeddedPkg/Library/PrePiHobLib/PrePiHobLib.inf
      PrePiHobListPointerLib|ArmPlatformPkg/Library/PrePiHobListPointerLib/PrePiHobListPointerLib.inf
      MemoryAllocationLib|EmbeddedPkg/Library/PrePiMemoryAllocationLib/PrePiMemoryAllocationLib.inf
  }

  #
  # DXE Core
  #
  MdeModulePkg/Core/Dxe/DxeMain.inf {
    <LibraryClasses>
      NULL|MdeModulePkg/Library/DxeCrc32GuidedSectionExtractLib/DxeCrc32GuidedSectionExtractLib.inf
  }

  MdeModulePkg/Universal/PCD/Dxe/Pcd.inf

  #
  # Architecture Protocol DXE Drivers
  #
  MdeModulePkg/Universal/SecurityStubDxe/SecurityStubDxe.inf
  MdeModulePkg/Universal/Metronome/Metronome.inf
  MdeModulePkg/Universal/CapsuleRuntimeDxe/CapsuleRuntimeDxe.inf
  ArmPkg/Drivers/CpuDxe/CpuDxe.inf
  ArmPkg/Drivers/ArmGicDxe/ArmGicDxe.inf
  ArmPkg/Drivers/TimerDxe/TimerDxe.inf
# Removed: A733 lacks SBSA Generic Watchdog at standard address
# ArmPkg/Drivers/GenericWatchdogDxe/GenericWatchdogDxe.inf
  MdeModulePkg/Universal/WatchdogTimerDxe/WatchdogTimer.inf

  #
  # Memory / Variable Services
  #
  MdeModulePkg/Core/RuntimeDxe/RuntimeDxe.inf
  MdeModulePkg/Universal/Variable/RuntimeDxe/VariableRuntimeDxe.inf {
    <LibraryClasses>
      # Depex on gEdkiiNvVarStoreFormattedGuid: wait until SunxiSdFvbDxe has
      # loaded (or formatted) the store before reading it.
      NULL|EmbeddedPkg/Library/NvVarStoreFormattedLib/NvVarStoreFormattedLib.inf
  }
  MdeModulePkg/Universal/MonotonicCounterRuntimeDxe/MonotonicCounterRuntimeDxe.inf
  MdeModulePkg/Universal/ResetSystemRuntimeDxe/ResetSystemRuntimeDxe.inf {
    <LibraryClasses>
      ResetSystemLib|ArmPkg/Library/ArmPsciResetSystemLib/ArmPsciResetSystemLib.inf
  }
  EmbeddedPkg/RealTimeClockRuntimeDxe/RealTimeClockRuntimeDxe.inf

  #
  # Console
  #
  MdeModulePkg/Universal/Console/ConPlatformDxe/ConPlatformDxe.inf
  MdeModulePkg/Universal/Console/ConSplitterDxe/ConSplitterDxe.inf
  MdeModulePkg/Universal/Console/TerminalDxe/TerminalDxe.inf
  MdeModulePkg/Universal/Console/GraphicsConsoleDxe/GraphicsConsoleDxe.inf
  MdeModulePkg/Universal/SerialDxe/SerialDxe.inf

  #
  # Disk / Storage (add AHCI/UFS/eMMC drivers when SoC drivers are ready)
  #
  MdeModulePkg/Universal/Disk/DiskIoDxe/DiskIoDxe.inf
  MdeModulePkg/Universal/Disk/PartitionDxe/PartitionDxe.inf
  MdeModulePkg/Universal/Disk/UnicodeCollation/EnglishDxe/EnglishDxe.inf
  FatPkg/EnhancedFatDxe/Fat.inf

  #
  # USB Host: A733 has 1x xHCI (USB3) at 0x06A00000 + 2x EHCI (USB2) at
  # 0x04101000 / 0x04200000. SunxiUsbDxe registers them as NonDiscoverable
  # devices so the generic XhciDxe / EhciDxe drivers attach.
  #
  Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiNonDiscoverablePciDeviceDxe/NonDiscoverablePciDeviceDxe.inf
  MdeModulePkg/Bus/Pci/XhciDxe/XhciDxe.inf
  Silicon/Allwinner/A733Pkg/Drivers/EhciDxe/EhciDxe.inf
  Silicon/Allwinner/A733Pkg/Drivers/OhciDxe/OhciDxe.inf   # USB 1.1 companions (keyboards on USB2-only ports)
  Silicon/Allwinner/A733Pkg/Drivers/UsbBusDxe/UsbBusDxe.inf   # upstream + CDC configuration choice (README.md)
  MdeModulePkg/Bus/Usb/UsbMassStorageDxe/UsbMassStorageDxe.inf
  MdeModulePkg/Bus/Usb/UsbKbDxe/UsbKbDxe.inf
  Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiUsbDxe/SunxiUsbDxe.inf
  # Board power: switch on the Ethernet PHY rail (AXP8191 DC1SW1) so any OS finds the PHY powered.
  Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiPmicDxe/SunxiPmicDxe.inf
  Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiSocHandoffDxe/SunxiSocHandoffDxe.inf

  #
  # SD card: SMHC0 @ 0x04020000. State-replay BlockIo driver (PIO reads) so
  # EDK2 can load the kernel/initrd/dtb from the SD directly — no USB stick.
  #
  Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiMmcDxe/SunxiMmcDxe.inf
  Silicon/Allwinner/A733Pkg/Drivers/SunxiSdFvbDxe/SunxiSdFvbDxe.inf

  #
  # SPI0 master + SPI-NOR probe (state-replay PIO). Read-only first step
  # toward EDK2 owning the on-board 16 MB SPI-NOR -> persistent UEFI vars.
  #
  # SPI-NOR backed FVB for persistent UEFI variables (replaces the SunxiSpiDxe probe)
  # SunxiNorFvbDxe: left out in phase 1 (A7A has a 1.8 V 25Q64JW; add after the SD soak)
  MdeModulePkg/Universal/FaultTolerantWriteDxe/FaultTolerantWriteDxe.inf

  #
  #
  # PCIe / NVMe: SunxiPcieDxe brings the A733 RC + combo-phy1 up from cold
  # (U-Boot leaves it off), trains Gen3 x1 and registers the NVMe controller
  # (BAR0 0x22100000) as a NonDiscoverable NVMe device for NvmExpressDxe.
  #
  Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiPcieDxe/SunxiPcieDxe.inf
  Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiHdmiDxe/SunxiHdmiDxe.inf
  MdeModulePkg/Bus/Pci/NvmExpressDxe/NvmExpressDxe.inf

  #
  # Display: SimpleFB GOP — exposes BSP-programmed framebuffer as GOP
  #
  Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiSimpleFbGopDxe/SunxiSimpleFbGopDxe.inf

  #
  # SMBIOS: producer (generic) + platform record publisher. Without these
  # the FrontPage falls back to the placeholder 'Wonder Computer Model
  # 1000Z' strings; with them, Setup shows real CPU/memory/board info.
  #
  MdeModulePkg/Universal/SmbiosDxe/SmbiosDxe.inf {
    <LibraryClasses>
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }
  Platform/OrangePi/OrangePi4ProPkg/Drivers/OrangePiLogoDxe/OrangePiLogoDxe.inf
  Platform/OrangePi/OrangePi4ProPkg/Drivers/SunxiSmbiosDxe/SunxiSmbiosDxe.inf {
    <LibraryClasses>
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }

  #
  # Network: GMAC0 board glue -> Synopsys EQoS SNP (imported, BSD-2-Clause-Patent) -> NetworkPkg stack.
  #
  Silicon/Allwinner/A733Pkg/Drivers/SunxiGmacPlatformDxe/SunxiGmacPlatformDxe.inf
  Silicon/Synopsys/DesignWare/Drivers/DwcEqosSnpDxe/DwcEqosSnpDxe.inf
  #
  # USB network adapters (CDC ECM / NCM / RNDIS -> SNP), alongside GMAC0.
  #
  MdeModulePkg/Bus/Usb/UsbNetwork/NetworkCommon/NetworkCommon.inf
  MdeModulePkg/Bus/Usb/UsbNetwork/UsbCdcEcm/UsbCdcEcm.inf
  MdeModulePkg/Bus/Usb/UsbNetwork/UsbCdcNcm/UsbCdcNcm.inf
  MdeModulePkg/Bus/Usb/UsbNetwork/UsbRndis/UsbRndis.inf
  SecurityPkg/Hash2DxeCrypto/Hash2DxeCrypto.inf    # Hash2 (SHA-256) - TcpDxe depex, RFC 6528 ISNs
!include NetworkPkg/NetworkComponents.dsc.inc
!if $(A733_TEST_TIMER_RNG) == FALSE
  Silicon/Allwinner/A733Pkg/Drivers/SunxiCeTrngDxe/SunxiCeTrngDxe.inf   # EFI_RNG_PROTOCOL (Raw) from the CE TRNG
  Silicon/Allwinner/A733Pkg/Drivers/SunxiAic8800Dxe/SunxiAic8800Dxe.inf # Wi-Fi: AIC8800D80 on USB here (a69c:8d80 behind the on-board hub), SNP + A733_WIFI_PROTOCOL
  Platform/OrangePi/OrangePiZero3WPkg/Application/WifiTest/WifiTest.inf # bench test (not in the FV)
!else
  Silicon/Allwinner/A733Pkg/Drivers/A733TestRngDxe/A733TestRngDxe.inf {
    <LibraryClasses>
      RngLib|MdeModulePkg/Library/BaseRngLibTimerLib/BaseRngLibTimerLib.inf
  }
!endif

  #
  # Boot Manager
  #
  MdeModulePkg/Universal/BdsDxe/BdsDxe.inf {
    <LibraryClasses>
      NULL|Platform/OrangePi/OrangePi4ProPkg/Library/A733BootDescriptionLib/A733BootDescriptionLib.inf
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }
  Platform/OrangePi/OrangePi4ProPkg/Application/ByaiUiApp/UiApp.inf {
    <LibraryClasses>
      NULL|Platform/OrangePi/OrangePi4ProPkg/Library/A733BootDescriptionLib/A733BootDescriptionLib.inf
      # Setup front page entries (without these it shows only Language / Continue / Reset).
      NULL|MdeModulePkg/Library/DeviceManagerUiLib/DeviceManagerUiLib.inf
      NULL|MdeModulePkg/Library/BootManagerUiLib/BootManagerUiLib.inf
      NULL|MdeModulePkg/Library/BootMaintenanceManagerUiLib/BootMaintenanceManagerUiLib.inf
      FileExplorerLib|MdeModulePkg/Library/FileExplorerLib/FileExplorerLib.inf
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }
  MdeModulePkg/Universal/DevicePathDxe/DevicePathDxe.inf
  MdeModulePkg/Universal/HiiDatabaseDxe/HiiDatabaseDxe.inf {
    <LibraryClasses>
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }
  MdeModulePkg/Universal/SetupBrowserDxe/SetupBrowserDxe.inf {
    <LibraryClasses>
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }
  MdeModulePkg/Universal/DisplayEngineDxe/DisplayEngineDxe.inf {
    <LibraryClasses>
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }

  #
  # BootManagerMenuApp — dedicated boot picker (F11/F12 hot-key target).
  # DriverHealthManagerDxe — populates the 'Driver Health' menu entry in
  # the Front Page so a half-attached driver can be inspected.
  #
  MdeModulePkg/Application/BootManagerMenuApp/BootManagerMenuApp.inf {
    <LibraryClasses>
      NULL|Platform/OrangePi/OrangePi4ProPkg/Library/A733BootDescriptionLib/A733BootDescriptionLib.inf
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }
  MdeModulePkg/Universal/DriverHealthManagerDxe/DriverHealthManagerDxe.inf {
    <LibraryClasses>
      PcdLib|MdePkg/Library/DxePcdLib/DxePcdLib.inf
  }

  #
  # UEFI Shell
  #
  ShellPkg/Application/Shell/Shell.inf {
    <LibraryClasses>
      ShellCommandLib|ShellPkg/Library/UefiShellCommandLib/UefiShellCommandLib.inf
      NULL|ShellPkg/Library/UefiShellLevel2CommandsLib/UefiShellLevel2CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellLevel1CommandsLib/UefiShellLevel1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellLevel3CommandsLib/UefiShellLevel3CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellDriver1CommandsLib/UefiShellDriver1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellDebug1CommandsLib/UefiShellDebug1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellInstall1CommandsLib/UefiShellInstall1CommandsLib.inf
      NULL|ShellPkg/Library/UefiShellNetwork1CommandsLib/UefiShellNetwork1CommandsLib.inf
      HandleParsingLib|ShellPkg/Library/UefiHandleParsingLib/UefiHandleParsingLib.inf
      PrintLib|MdePkg/Library/BasePrintLib/BasePrintLib.inf
      BcfgCommandLib|ShellPkg/Library/UefiShellBcfgCommandLib/UefiShellBcfgCommandLib.inf
    <PcdsFixedAtBuild>
      gEfiShellPkgTokenSpaceGuid.PcdShellLibAutoInitialize|FALSE
  }

  #
  # BootDebian — native EDK2 hand-off to an EFI-stub Linux kernel on USB
  # (installs the FDT config table + initrd LoadFile2, then LoadImage/StartImage
  # \Image). Registered as a boot option by PlatformBootManagerLib; retires GRUB.
  #
  Platform/OrangePi/OrangePi4ProPkg/Drivers/BootDebian/BootDebian.inf
