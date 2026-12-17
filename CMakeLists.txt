cmake_minimum_required(VERSION 3.20.0)

# The nice!nano board definition lives in this repository.
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_LIST_DIR})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(hm_ble_bridge)

target_sources(app PRIVATE
	src/main.c
	src/hm_proto.c
	src/hm_radio.c
	src/hmcfg.c
	src/ble.c
	src/bootloader.c
	src/console.c
	src/blelog.c
)

# Radio time slots: nrf_flash_sync_*() from the nRF flash driver
target_include_directories(app PRIVATE ${ZEPHYR_BASE}/drivers/flash)

# Firmware version: git describe of the checkout (the build container runs as
# another user, hence safe.directory), or FW_VERSION from the environment.
if(DEFINED ENV{FW_VERSION})
	set(FW_VERSION $ENV{FW_VERSION})
else()
	execute_process(
		COMMAND git -c safe.directory=* describe --always --dirty
		WORKING_DIRECTORY ${CMAKE_CURRENT_LIST_DIR}
		OUTPUT_VARIABLE FW_VERSION
		OUTPUT_STRIP_TRAILING_WHITESPACE
		ERROR_QUIET)
endif()
if(NOT FW_VERSION)
	set(FW_VERSION "unknown")
endif()
target_compile_definitions(app PRIVATE FW_VERSION="${FW_VERSION}")

# Initial clock for the request timestamp until a real time source exists
string(TIMESTAMP BUILD_EPOCH "%s" UTC)
target_compile_definitions(app PRIVATE BUILD_EPOCH=${BUILD_EPOCH})
