[PcdsFixedAtBuild.common]
  gArmTokenSpaceGuid.PcdSystemMemorySize|0x400000000        # 16GB physical RAM (SM8750_16+512)

  # Redmi K90 Ultra (warsaw) 1280x2772 LTPO CMD-Mode OLED (Panel_P12X_42_02_0a)
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferWidth|1280
  gAndromedaPkgTokenSpaceGuid.PcdMipiFrameBufferHeight|2772

  # SMBIOS Info (Redmi K90 Ultra / warsaw)
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemBrand|"Xiaomi"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemRetailSku|"M332BF"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemRetailModel|"Redmi K90 Ultra"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosSystemModel|"Redmi K90 Ultra"
  gAndromedaPkgTokenSpaceGuid.PcdSmbiosBoardModel|"warsaw"

  gAndromedaPkgTokenSpaceGuid.PcdABLProduct|"warsaw"
  gAndromedaPkgTokenSpaceGuid.PcdBootHwWdogGuard|TRUE

[PcdsDynamicDefault.common]
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoHorizontalResolution|1280
  gEfiMdeModulePkgTokenSpaceGuid.PcdVideoVerticalResolution|2772
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoHorizontalResolution|1280
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupVideoVerticalResolution|2772
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutColumn|160  # 1280 / 8
  gEfiMdeModulePkgTokenSpaceGuid.PcdSetupConOutRow|145     # 2772 / 19
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutColumn|160       # 1280 / 8
  gEfiMdeModulePkgTokenSpaceGuid.PcdConOutRow|145          # 2772 / 19
