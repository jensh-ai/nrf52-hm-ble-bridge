cmake_minimum_required(VERSION 3.20.0)

# The nice!nano board definition lives in this repository.
list(APPEND BOARD_ROOT ${CMAKE_CURRENT_LIST_DIR})

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(hoymiles_ble)

target_sources(app PRIVATE
	src/main.c
	src/hm_proto.c
	src/hm_radio.c
	src/ble.c
)

# Radio time slots: nrf_flash_sync_*() from the nRF flash driver
target_include_directories(app PRIVATE ${ZEPHYR_BASE}/drivers/flash)

# The inverter serial number stays out of git: it comes from the environment
# variable INVERTER_SERIAL (or -DINVERTER_SERIAL=... on the command line).
if(DEFINED ENV{INVERTER_SERIAL})
	set(INVERTER_SERIAL $ENV{INVERTER_SERIAL} CACHE STRING "Inverter serial number" FORCE)
endif()
if(NOT INVERTER_SERIAL MATCHES "^[0-9A-Fa-f]+$")
	message(FATAL_ERROR "INVERTER_SERIAL not set: export INVERTER_SERIAL=<12-digit serial>")
endif()
target_compile_definitions(app PRIVATE INVERTER_SERIAL="${INVERTER_SERIAL}")

string(TIMESTAMP BUILD_EPOCH "%s" UTC)
target_compile_definitions(app PRIVATE BUILD_EPOCH=${BUILD_EPOCH})
