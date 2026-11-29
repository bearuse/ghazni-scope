# Ghazni Scope recorder for Zephyr (docs/ZEPHYR.md). MIT License - see LICENSE.
if(CONFIG_GHAZNI_SCOPE)
  zephyr_library()
  zephyr_library_sources(scope_zephyr.c)
  zephyr_include_directories(. ${CMAKE_CURRENT_LIST_DIR}/../../include)
  zephyr_library_include_directories(${ZEPHYR_BASE}/kernel/include)     # ksched.h: idle thread, wait queues
  # our tracing_user.h first: it takes Zephyr's (#include_next) and adds the
  # kernel objects (which semaphore, mutex or message queue a thread waits on)
  target_include_directories(zephyr_interface BEFORE INTERFACE ${CMAKE_CURRENT_LIST_DIR}/include)
endif()
