zephyr_include_directories(include)
zephyr_library()
zephyr_library_sources(rig.c)
zephyr_library_include_directories($ENV{RIG_FIRMWARE}/app/src $ENV{RIG_FIRMWARE}/core)
# The band's own calls pass through rig.c, so that it can write down when they happen. The code of the band stays as it is
foreach(f power_init nor_start raw_init afe_init ble_init ble_tick imu_take afe_ppg)
  zephyr_ld_options(-Wl,--wrap=${f})
endforeach()
