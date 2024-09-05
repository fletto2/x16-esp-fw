set(srcs main.c wifi.c reset.c globals.c device.c config/task.c config/load.c config/wifi.c config/client.c config/wifi_menu.c config/hostname_menu.c config/log_menu.c config/main_menu.c config/key_repeat_menu.c hid/boot_kb.c hid/boot_mouse.c hid/hid.c disk.c)

if (CONFIG_X_USB_HOST_ENABLE)
    list(APPEND srcs usb/hid.c usb/usb.c usb/msc.c)
endif()

if (CONFIG_X_SD_ENABLE)
    list(APPEND srcs sd.c)
endif()

if (CONFIG_X_SPI_DEV_ENABLE)
    list(APPEND srcs spi.c)
endif()

if (CONFIG_X_DOS_ENABLE)
    list(APPEND srcs dos/dos.c)
    list(APPEND srcs dos/vdev.c)
    if (CONFIG_X_SD_ENABLE)
        list(APPEND srcs dos/vfs.c)
    endif()
    if (CONFIG_X_SMB_ENABLE)
        list(APPEND srcs dos/smb.c)
    endif()
endif()

if (CONFIG_X_VERA_FLASH_ENABLE)
    list(APPEND srcs flash.c)
endif()

if (CONFIG_X_I2C_ENABLE)
    list(APPEND srcs i2c.c)
endif()

if (CONFIG_X_WEBDAV_ENABLE)
    list(APPEND srcs webdav.c)
endif()

if (CONFIG_X_SCREEN_ENABLE)
    list(APPEND srcs screen.c)
endif()

if (CONFIG_X_NET_ENABLE)
    list(APPEND srcs net.c)
endif()

idf_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS include
    EMBED_FILES ../x16/net/build/net.bin ../x16/net/build/cfg.prg
)
