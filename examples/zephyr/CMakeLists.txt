# The Ghazni Scope demo on Zephyr (docs/ZEPHYR.md):
#   west build -b native_sim/native/64 examples/zephyr -- -DZEPHYR_EXTRA_MODULES=$PWD/targets/zephyr
# (or: make -C examples/zephyr, with ZEPHYR_BASE set)
cmake_minimum_required(VERSION 3.20.0)
list(APPEND ZEPHYR_EXTRA_MODULES ${CMAKE_CURRENT_SOURCE_DIR}/../../targets/zephyr)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(scope_demo)
target_sources(app PRIVATE src/main.c)
