[PcdsFixedAtBuild.common]
  gQcomTokenSpaceGuid.PcdOemXiaomiSkipSpssShare|TRUE
  # The stock v4 boot image contains only the kernel.

  gArmTokenSpaceGuid.PcdSystemMemorySize|0x300000000        # 12GB baseline (RamPartitionDxe probes full RAM)

  # Xiaomi 13 (fuxi) 1080x2400 M3 OLED (Panel_M3_38_0c_0a_dsc_cmd)
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferWidth|1080
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferHeight|2400

  # Top safe area for centered punch-hole camera (matches Xiaomi phone profiles)
  gQcomTokenSpaceGuid.PcdPablTopSafeAreaPx|120

  # Display Caller
  gAndromedaPkgTokenSpaceGuid.PcdDisplayCallerExitDisableDisplay|FALSE
  gAndromedaPkgTokenSpaceGuid.PcdDisplayCallerStallBeforeEnable|1000

  # SM8550 QcomWDogDxe uses SCM/SMC IDs (not Gunyah 0x86000005..08): verified by disassembly
  gAndromedaPkgTokenSpaceGuid.PcdBootHwWdogGuard|FALSE

  # Keep the boot logo clear of PrePi diagnostics.
  gAndromedaPkgTokenSpaceGuid.PcdPablEarlyVerboseScreenLog|FALSE

  # SMBIOS Info (Xiaomi 13 / fuxi)
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemBrand|"Xiaomi"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"2211133C"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"Xiaomi 13"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Xiaomi 13"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosBoardModel|"fuxi"

  gAndromedaPkgTokenSpaceGuid.PcdSmbiosProcessorModel|"Snapdragon (TM) 8 Gen 2"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosProcessorRetailModel|"SM8550"

  gAndromedaPkgTokenSpaceGuid.PcdABLProduct|"fuxi"

[PcdsDynamicDefault.common]
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoHorizontalResolution|1080
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoVerticalResolution|2400
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoHorizontalResolution|1080
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution|2400
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutColumn|135
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutRow|126
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutColumn|135
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutRow|126
