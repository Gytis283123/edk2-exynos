[Defines]
  PLATFORM_NAME                  = a54x
  PLATFORM_GUID                  = 7a3f5d21-9c48-4b6e-8d2f-31e5a90c4b77
  PLATFORM_VERSION               = 0.2
  DSC_SPECIFICATION              = 0x00010019
  OUTPUT_DIRECTORY               = Build/$(PLATFORM_NAME)
  SUPPORTED_ARCHITECTURES        = AARCH64
  BUILD_TARGETS                  = DEBUG|RELEASE
  SKUID_IDENTIFIER               = DEFAULT
  FLASH_DEFINITION               = Platform/Samsung/exynos1380/exynos1380.fdf
  DEVICE_DXE_FV_COMPONENTS       = Platform/Samsung/exynos1380/exynos1380.fdf.inc

!include Platform/Samsung/exynos1380/exynos1380.dsc

[BuildOptions.common]
  GCC:*_*_AARCH64_CC_FLAGS = -DENABLE_SIMPLE_INIT

[PcdsFixedAtBuild.common]
  gSamsungTokenSpaceGuid.PcdMipiFrameBufferWidth|1080
  gSamsungTokenSpaceGuid.PcdMipiFrameBufferHeight|2340

  # Simple Init
  gSimpleInitTokenSpaceGuid.PcdGuiDefaultDPI|420

  gRenegadePkgTokenSpaceGuid.PcdDeviceVendor|"Samsung"
  gRenegadePkgTokenSpaceGuid.PcdDeviceProduct|"Galaxy A54 5G"
  gRenegadePkgTokenSpaceGuid.PcdDeviceCodeName|"a54x"
