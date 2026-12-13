# Vendored u8g2 (github.com/olikraus/u8g2), csrc/ only.
# u8g2_fonts.c and u8x8_fonts.c have been trimmed to the fonts this firmware
# uses -- restore them from upstream if you need more.
file(GLOB U8G2_SRCS ${CMAKE_CURRENT_SOURCE_DIR}/csrc/*.c)

idf_component_register(
    SRCS ${U8G2_SRCS}
    INCLUDE_DIRS csrc)
