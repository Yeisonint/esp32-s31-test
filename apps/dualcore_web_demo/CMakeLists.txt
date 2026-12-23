# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(dualcore_web_demo)

target_sources(app PRIVATE
  src/main.c
  src/audio_dsp.c
  src/bt_audio.c
  src/led_ctrl.c
  src/lp_link.c
  src/tft_ui.c
  src/web_server.c
  src/web_ws.c
  src/wifi_ctrl.c
  ../common/weact_tft/weact_tft_pads.c
)

# The DSP loops are CPU bound: build them for speed (the app default is -Os).
set_source_files_properties(src/audio_dsp.c PROPERTIES COMPILE_OPTIONS -O2)

# SMP build: mbedTLS / TF-PSA-Crypto locks (smp.conf sets CONFIG_TF_PSA_CRYPTO_USER_CONFIG_FILE).
if(CONFIG_SMP AND CONFIG_TF_PSA_CRYPTO)
  target_sources(app PRIVATE src/tls_threading.c)
  zephyr_include_directories(tls_threading)
endif()

# Generated artifacts (fw-docs embed header) live outside src/ so agents and
# code graphs do not index them.
target_include_directories(app PRIVATE generated)

# Iterable section holding the HTTP resources of the web_http service.
zephyr_linker_sources(SECTIONS sections-rom.ld)
zephyr_linker_section(NAME http_resource_desc_web_http KVMA FLASH GROUP RODATA_REGION
		      SUBALIGN Z_LINK_ITERABLE_SUBALIGN)

# Fail the link, not the boot, when the load image reaches MCUboot's DRAM.
zephyr_linker_sources(SECTIONS sections-dram-limit.ld)

# Portal page: gzip at build time into the build tree, embedded by web_server.c.
set(gen_dir ${ZEPHYR_BINARY_DIR}/include/generated/web)
generate_inc_file_for_target(app ${CMAKE_CURRENT_SOURCE_DIR}/web/index.html
			     ${gen_dir}/index.html.gz.inc --gzip)

# TLS server certificate: generated once per build tree, never committed.
set(tls_dir ${CMAKE_CURRENT_BINARY_DIR}/tls)
add_custom_command(
  OUTPUT ${tls_dir}/cert.der ${tls_dir}/key.der
  COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/gen_tls_cert.sh ${tls_dir}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/gen_tls_cert.sh
  VERBATIM)
foreach(part cert key)
  generate_inc_file_for_target(app ${tls_dir}/${part}.der ${gen_dir}/tls_${part}.der.inc)
endforeach()
