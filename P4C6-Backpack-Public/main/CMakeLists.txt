if(CONFIG_ESP_HOSTED_SPI_HOST_INTERFACE)
    message(FATAL_ERROR
        "ESP-Hosted must use SDIO on this board. SPI2 is used by the OSD.")
endif()

idf_component_register(
    SRCS
        "app_main.c"
        "board_i2c.c"
        "analog_in.c"
        "buttons.c"
        "rx5808.c"
        "tvp5150.c"
        "u8g2_hal.c"
        "display_oled.c"
        "display_fpga.c"
        "video_input.c"
        "video_scale.c"
        "ts_mux.c"
        "board_h264.c"
        "sd_recorder.c"
        "recording_name.c"
        "recorder.c"
        "recording_sink.c"
        "self_test.c"
        "ui.c"
        "crsf_telem.c"
        "backpack.c"
    INCLUDE_DIRS "./"
    PRIV_REQUIRES
        esp_psram esp_timer esp_hw_support
        esp_driver_gpio esp_driver_spi esp_driver_i2c esp_adc
        esp_driver_sdmmc sdmmc fatfs
        esp_wifi esp_netif esp_event nvs_flash
        esp_video esp_driver_parlio esp_mm
        esp_partition esp_rom
        esp_hosted esp_wifi_remote esp_now_hosted_host
        u8g2)

# Write the ESP32-C6 ESP-NOW co-processor image into the c6_fw partition on
# `idf.py flash`; backpack.c forwards it to the C6 over SDIO when needed.
# Wrapped behind a 16-byte header: esptool rejects raw C6 images on a P4.
idf_build_get_property(python PYTHON)
idf_build_get_property(build_dir BUILD_DIR)
set(c6_src "${CMAKE_CURRENT_LIST_DIR}/../c6_firmware/network_adapter.bin")
set(c6_img "${build_dir}/c6_fw.img")
set(c6_wrap "${CMAKE_CURRENT_LIST_DIR}/../c6_firmware/wrap_c6_image.py")
add_custom_command(OUTPUT "${c6_img}"
    COMMAND ${python} "${c6_wrap}" "${c6_src}" "${c6_img}"
    DEPENDS "${c6_src}" "${c6_wrap}"
    VERBATIM)
add_custom_target(c6_fw_img ALL DEPENDS "${c6_img}")
# `flash` depends on the app, not on ALL: tie the image to this component.
add_dependencies(${COMPONENT_LIB} c6_fw_img)
esptool_py_flash_to_partition(flash "c6_fw" "${c6_img}")

# The packed-pixel hot loop must not use the project's debug optimisation.
set_source_files_properties(video_scale.c PROPERTIES COMPILE_OPTIONS "-O2")
