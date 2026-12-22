# 键盘配列布局：每工程只编译一个, 切换时重新配置即可, cmake -B build -DKBD_MAP=40base
set(KBD_MAPS rayu40 rayu60 rot68 rot80)
set(KBD_MAP "rot80" CACHE STRING "键盘配列布局（keyboards/product 下的目录名，每工程只选一个）")
set_property(CACHE KBD_MAP PROPERTY STRINGS ${KBD_MAPS})

if(NOT KBD_MAP IN_LIST KBD_MAPS)
    message(FATAL_ERROR "KBD_MAP=${KBD_MAP} 不存在，可选：${KBD_MAPS}")
endif()

sdk_inc(${KBD_MAP})
sdk_app_src(${KBD_MAP}/_keymap.c ${KBD_MAP}/_rgbmap.c)
