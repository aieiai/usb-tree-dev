# 本文件由 script/localize_project.py 基于 HPM SDK 示例生成。
# 示例路径：samples/cherryusb/device/hid/keyboard_threadx
# 下面保留示例原有的 CONFIG_*、源文件列表和注释，便于对照 SDK 升级。

# Copyright (c) 2021-2023 HPMicro
# SPDX-License-Identifier: BSD-3-Clause

cmake_minimum_required(VERSION 3.13)

set(CONFIG_CHERRYUSB 1)
set(CONFIG_USB_DEVICE 1)
set(CONFIG_USB_DEVICE_HID 1)
set(CONFIG_USB_DEVICE_GAMEPAD 1)
set(CONFIG_ECLIPSE_THREADX 1)
#set(CONFIG_ECLIPSE_THREADX_TIMER_RESOURCE_MTIMER 1) to use mchtmr as system's tick source
#set(CONFIG_ECLIPSE_THREADX_TIMER_RESOURCE_MTIMER 1)
set(CONFIG_SEGGER_RTT 1)
# set(CONFIG_SEGGER_RTT_PRINTF 1)


include(${CMAKE_CURRENT_SOURCE_DIR}/cmake/git.cmake)

# 由本地化脚本注入：APP_NAME 必须在 find_package 之前定义
set(APP_NAME usb-dev)
# 引入工程内本地化 SDK、编译工具链和构建工具路径
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/localized_sdk.cmake)
    include(${CMAKE_CURRENT_SOURCE_DIR}/localized_sdk.cmake)
else()
    message(FATAL_ERROR "未找到 localized_sdk.cmake，请先运行 python script/setup.py 补齐工程环境")
endif()

# get git message
get_git_branch(GIT_BRANCH)
get_git_hash(GIT_HASH SHORT8)
get_git_author(GIT_AUTHOR)

set(HEAP_SIZE  0x800)
set(STACK_SIZE 0x2000)

set(RV_ABI  "ilp32f")
set(RV_ARCH "rv32imafc_zicsr_zifencei")

find_package(hpm-sdk REQUIRED HINTS $ENV{HPM_SDK_BASE})
project(${APP_NAME})

# SoC identity from the SDK, used by hal_chip and the chip specific flash layout.
if(NOT DEFINED HPM_SOC OR NOT DEFINED HPM_SOC_SERIES)
    message(FATAL_ERROR "HPM SDK did not report HPM_SOC/HPM_SOC_SERIES")
endif()
message(STATUS "Target SoC: ${HPM_SOC} (${HPM_SOC_SERIES}), board: ${BOARD}")
sdk_compile_definitions("-DCHIP_SOC=${HPM_SOC}")
sdk_compile_definitions("-DCHIP_SERIES_${HPM_SOC_SERIES}")
sdk_compile_definitions("-DCHIP_BOARD_${BOARD}")
sdk_compile_options("-O2")

sdk_compile_definitions(-DUSE_NONVECTOR_MODE=1)
sdk_compile_definitions(-DDISABLE_IRQ_PREEMPTIVE=1)
sdk_compile_definitions(-DCONFIG_NDEBUG_CONSOLE=1)
sdk_compile_definitions(-DBOARD_SHOW_CLOCK=0)
sdk_compile_definitions(-DBOARD_SHOW_BANNER=0)

# Automatic injection
if(GIT_HASH)
    sdk_compile_definitions(-DROTVER_GIT_HASH=0x${GIT_HASH})
    sdk_compile_definitions("-DROTVER_GIT_HASH_STR=\"${GIT_HASH}\"")
endif()

# Build timestamp injected into OBI, format YYYYMMDDHHMMSS.
string(TIMESTAMP APP_BUILD_TIME "%Y%m%d%H%M%S")
# 时间戳每次 configure 都会变化，只注入 rotver.c；其他文件通过
# rotver_get_cd() 取值，避免时间戳变化触发大面积重编。
set_source_files_properties(
    ${CMAKE_CURRENT_SOURCE_DIR}/rot/ver/rotver.c
    PROPERTIES COMPILE_DEFINITIONS "ROTVER_BUILD_TIME=\"${APP_BUILD_TIME}\""
)

if(TARGET app)
    target_compile_options(app PRIVATE "-Wextra") # "-Wignored-qualifiers"
endif()

add_subdirectory(src)
add_subdirectory(keyboards)
add_subdirectory(rot)
add_subdirectory(tu)
# add_subdirectory(tests/cst)
sdk_inc(config)


sdk_ses_opt_debug_connection(J-Link)
sdk_ses_opt_debug_jlink_speed(50000)

if (CONFIG_SEGGER_RTT)
    sdk_ses_opt_lib_io_type(RTT)
endif()

generate_ide_projects()



# ---- 以下由 script/localize_project.py 注入，重新本地化时保留 ----
# assert() 会把源码绝对路径（__FILE__）编译进 flash，本地化 SDK 目录名较长，
# 会让固件体积随工程路径变化。映射成相对路径后构建结果可复现。
if(DEFINED ENV{HPM_SDK_BASE})
    sdk_compile_options("-ffile-prefix-map=$ENV{HPM_SDK_BASE}=hpm_sdk")
endif()

# release 构建默认关闭 assert：断言字符串只占 flash，release 下没有调试价值。
# 需要在 release 中保留断言时，配置时加 -DAPP_KEEP_ASSERT_IN_RELEASE=ON。
option(APP_KEEP_ASSERT_IN_RELEASE "release 构建保留 assert" OFF)
string(TOLOWER "${CMAKE_BUILD_TYPE}" _APP_BUILD_TYPE)
if(_APP_BUILD_TYPE STREQUAL "release" AND NOT APP_KEEP_ASSERT_IN_RELEASE)
    sdk_compile_options("-DNDEBUG")
endif()
