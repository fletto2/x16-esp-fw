if ((NOT FW_CALYPSO) AND (NOT FW_DIY))
    set(FW_CALYPSO 1)
endif()

if (FW_CALYPSO)
    set(HW_SRC hw_calypso.c sd.c usb.c)
endif()

if (FW_DIY)
    set(HW_SRC hw_diy.c)
endif()

idf_component_register(
    SRCS main.c wifi.c dos/dos.c dos/smb.c spi.c flash.c snake.c i2c.c reset.c ${HW_SRC}
    INCLUDE_DIRS include
)

if (FW_CALYPSO)
    add_compile_definitions(FW_CALYPSO=1)
else()
    add_compile_definitions(FW_CALYPSO=0)
endif()

if (FW_DIY)
    add_compile_definitions(FW_DIY=1)
else()
    add_compile_definitions(FW_DIY=0)
endif()
