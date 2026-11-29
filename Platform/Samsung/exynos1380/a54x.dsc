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
  # v12.9: geometry is NOT set here any more. The panel scans out in landscape
  # (2340 x 1080, "decon-0: 2340 x 1080" in the stock kernel log). This file is
  # the active platform and its 1080x2340 override silently beat the value in
  # exynos1380.dsc, so every framebuffer write used a 1080-pixel stride on a
  # 2340-pixel-wide scanout: text and bands appeared rotated, wrapped and
  # squeezed into a strip. One definition only, in exynos1380.dsc.
  # Simple Init
  gSimpleInitTokenSpaceGuid.PcdGuiDefaultDPI|420

  gRenegadePkgTokenSpaceGuid.PcdDeviceVendor|"Samsung"
  gRenegadePkgTokenSpaceGuid.PcdDeviceProduct|"Galaxy A54 5G"
  gRenegadePkgTokenSpaceGuid.PcdDeviceCodeName|"a54x"
