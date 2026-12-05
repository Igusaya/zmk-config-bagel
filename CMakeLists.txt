# bagel_indicator（XIAO の LED で接続先とモードを出す）。左手のビルドで shield に bagel_indicator を足したときだけ入る
if(CONFIG_BAGEL_INDICATOR)
  zephyr_library()
  zephyr_library_sources(src/bagel_indicator.c)
  # ZMK のヘッダー（zmk/app/include）
  zephyr_library_include_directories(${CMAKE_SOURCE_DIR}/include)
endif()
