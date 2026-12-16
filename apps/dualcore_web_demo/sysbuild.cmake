ExternalZephyrProject_Add(
  APPLICATION dualcore_web_demo_lpcore
  SOURCE_DIR ${APP_DIR}/remote
  BOARD ${SB_CONFIG_ULP_REMOTE_BOARD}
)

sysbuild_add_dependencies(FLASH dualcore_web_demo_lpcore dualcore_web_demo)

if(SB_CONFIG_BOOTLOADER_MCUBOOT)
  sysbuild_add_dependencies(FLASH dualcore_web_demo mcuboot)
endif()
