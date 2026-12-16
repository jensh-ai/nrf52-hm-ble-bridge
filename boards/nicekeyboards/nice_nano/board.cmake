board_runner_args(jlink "--device=nRF52840_xxAA" "--speed=4000")
# Only copy to the nice!nano's UF2 drive (Board-ID from its INFO_UF2.TXT).
board_runner_args(uf2 "--board-id=nRF52840-nicenano")
if(CONFIG_BUILD_OUTPUT_UF2)
	include(${ZEPHYR_BASE}/boards/common/uf2.board.cmake)
endif()
include(${ZEPHYR_BASE}/boards/common/jlink.board.cmake)
