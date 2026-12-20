cmake_minimum_required(VERSION 3.28.0)

set(REMOTE_ZEPHYR_DIR ${CMAKE_CURRENT_BINARY_DIR}/../hello_dualcore_lpcore/zephyr)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(hello_dualcore)

target_sources(app PRIVATE src/main.c src/cpu1_probe.c src/cpu1_start.S)
