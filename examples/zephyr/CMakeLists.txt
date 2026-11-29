# The Ghazni Scope demo on Zephyr (docs/ZEPHYR.md):
#   west build -b native_sim/native/64 examples/zephyr -- -DZEPHYR_EXTRA_MODULES=$PWD/targets/zephyr
# (or: make -C examples/zephyr, with ZEPHYR_BASE set)
cmake_minimum_required(VERSION 3.20.0)
# our module, added to any given with -DZEPHYR_EXTRA_MODULES=... (Zephyr reads
# the command line's value before this file's, so append to that one too)
list(APPEND ZEPHYR_EXTRA_MODULES ${CMAKE_CURRENT_SOURCE_DIR}/../../targets/zephyr)
list(REMOVE_DUPLICATES ZEPHYR_EXTRA_MODULES)
set(ZEPHYR_EXTRA_MODULES "${ZEPHYR_EXTRA_MODULES}" CACHE STRING "Zephyr modules outside the west workspace" FORCE)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(scope_demo)
target_sources(app PRIVATE src/main.c)
