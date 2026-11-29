# The Ghazni Scope demo on Zephyr (docs/ZEPHYR.md):
#   west build -b native_sim/native/64 examples/zephyr -- -DZEPHYR_EXTRA_MODULES=$PWD/targets/zephyr
# (or: make -C examples/zephyr, with ZEPHYR_BASE set)
cmake_minimum_required(VERSION 3.20.0)
# our module, added to any given with -DZEPHYR_EXTRA_MODULES=... (Zephyr reads
# the command line's value before this file's, so append to that one too)
list(APPEND ZEPHYR_EXTRA_MODULES ${CMAKE_CURRENT_SOURCE_DIR}/../../targets/zephyr)
list(REMOVE_DUPLICATES ZEPHYR_EXTRA_MODULES)
set(ZEPHYR_EXTRA_MODULES "${ZEPHYR_EXTRA_MODULES}" CACHE STRING "Zephyr modules outside the west workspace" FORCE)
# settings that differ between Zephyr versions, chosen by what this Zephyr
# tree has (not by its number): conf/
set(ZB $ENV{ZEPHYR_BASE})
if(ZB)
  file(STRINGS ${ZB}/kernel/Kconfig pipes_opt REGEX "^config PIPES$")
  if(pipes_opt)                         # 4.0: k_pipe is an option
    list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conf/pipes.conf)
  endif()
  if(BOARD MATCHES "^native_sim")
    if(EXISTS ${ZB}/drivers/serial/Kconfig.native_pty)
      list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conf/native_sim-uart-pty.conf)
    else()
      list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_SOURCE_DIR}/conf/native_sim-uart-posix.conf)
    endif()
  endif()
endif()
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(scope_demo)
target_sources(app PRIVATE src/main.c)
