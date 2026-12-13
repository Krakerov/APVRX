# Project-local RX fix; common/TX and public headers come from the installed SDK.
file(TO_CMAKE_PATH "$ENV{IDF_PATH}" idf_root)
set(upstream "${idf_root}/components/esp_driver_parlio")
file(SHA256 "${upstream}/src/parlio_rx.c" upstream_rx_hash)
if(NOT upstream_rx_hash STREQUAL "500a7dbe012f7bf8d8de10c3be2b08d217247d8e9c091d2e02b18f9f03f8a5c7")
    message(FATAL_ERROR "PARLIO RX fix requires the reviewed ESP-IDF 5.5.5 driver; review it before upgrading SDK")
endif()
idf_component_register(
    SRCS "${upstream}/src/parlio_common.c"
         "${upstream}/src/parlio_tx.c"
         "parlio_rx.c"
    INCLUDE_DIRS "${upstream}/include"
    PRIV_INCLUDE_DIRS "${upstream}/src"
    PRIV_REQUIRES esp_pm esp_driver_gpio esp_mm esp_driver_bitscrambler
    LDFRAGMENTS "${upstream}/linker.lf")
