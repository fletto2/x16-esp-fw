if (FW_CALYPSO)
    set(CFG_SRC dos.c spi.c flash.c)
endif()

if (FW_DEVICE_ONLY)
    set(CFG_SRC dos.c spi.c)
endif()

if (FW_FLASH_ONLY)
    set(CFG_SRC flash.c)
endif()

idf_component_register(
    SRCS spitest.c wifi.c ${CFG_SRC}
    INCLUDE_DIRS include
)

if (FW_CALYPSO)
    add_compile_definitions(FW_CALYPSO=1)
else()
    add_compile_definitions(FW_CALYPSO=0)
endif()

if (FW_DEVICE_ONLY)
    add_compile_definitions(FW_DEVICE_ONLY=1)
else()
    add_compile_definitions(FW_DEVICE_ONLY=0)
endif()

if (FW_FLASH_ONLY)
    add_compile_definitions(FW_FLASH_ONLY=1)
else()
    add_compile_definitions(FW_FLASH_ONLY=0)
endif()
