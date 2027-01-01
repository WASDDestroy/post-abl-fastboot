[PcdsFixedAtBuild.common]
  # .12 ChargerEx may report this voltage even when the underlying query failed.
  gQcomTokenSpaceGuid.PcdPablBatteryFallbackMv|3500
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x200000000        # 8 GiB baseline (RamPartitionDxe probes full RAM)

  # SM8735P/TunaP yupei GIC: override SM8750 (Pakala) bases in QcomPkg.dsc.inc
  # Yupei vendor_boot DTB (runtime behavior not tested):
  # interrupt-controller@17100000: GICD=0x17100000 (0x10000), GICR=0x17180000 (0x200000);
  # msi-controller@17140000 (ITS, same +0x40000 slot as SM8750).
  gArmTokenSpaceGuid.PcdGicDistributorBase|0x17100000
  gArmTokenSpaceGuid.PcdGicRedistributorsBase|0x17180000
  gArmTokenSpaceGuid.PcdGicInterruptInterfaceBase|0x17140000

  gAndromedaPkgTokenSpaceGuid.PcdSmbiosProcessorModel|"Snapdragon (TM) 8s Gen 4"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosProcessorRetailModel|"SM8735P"

  # Xiaomi Pad 8 (yupei, P82) 3200x2136 dual-DSI DSC video
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferWidth|3200
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferHeight|2136

  # SMBIOS Info (Xiaomi Pad 8 / yupei)
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemBrand|"Xiaomi"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"25097RP43C"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"Xiaomi Pad 8"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Xiaomi Pad 8"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosBoardModel|"yupei"

  gAndromedaPkgTokenSpaceGuid.PcdABLProduct|"yupei"
  gAndromedaPkgTokenSpaceGuid.PcdBootHwWdogGuard|TRUE
  gQcomTokenSpaceGuid.PcdPablNoAvbSupported|TRUE
  gQcomTokenSpaceGuid.PcdOemReportWifiOnlyNoImei|TRUE

[PcdsDynamicDefault.common]
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoHorizontalResolution|3200
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoVerticalResolution|2136
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoHorizontalResolution|3200
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution|2136
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutColumn|400  # 3200 / 8
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutRow|112     # 2136 / 19
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutColumn|400       # 3200 / 8
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutRow|112          # 2136 / 19
