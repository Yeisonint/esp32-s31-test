ExternalZephyrProject_Add(
  APPLICATION hello_dualcore_lpcore
  SOURCE_DIR ${APP_DIR}/remote
  BOARD ${SB_CONFIG_ULP_REMOTE_BOARD}
)

sysbuild_add_dependencies(FLASH hello_dualcore_lpcore hello_dualcore)

if(SB_CONFIG_BOOTLOADER_MCUBOOT)
  sysbuild_add_dependencies(FLASH hello_dualcore mcuboot)
endif()
