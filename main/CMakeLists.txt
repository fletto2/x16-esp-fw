set(srcs
    main.c
    wifi.c
    reset.c
    globals.c
    device.c
    disk.c
    serial.c
    remote.c
    low_priority.c
    ntp.c
    sd.c
    spi.c
    flash.c
    webdav.c
    net.c
    i2c.c
    config/task.c
    config/load.c
    config/wifi.c
    config/client.c
    config/wifi_menu.c
    config/hostname_menu.c
    config/log_menu.c
    config/main_menu.c
    config/key_repeat_menu.c
    config/ntp_menu.c
    hid/boot_kb.c
    hid/boot_mouse.c
    hid/hid.c
    cfs/cfs.c
    cfs/cfs_fatfs.c
    usb/hid.c
    usb/usb.c
    usb/msc.c
    dos/dos.c
    dos/vdev.c
)

if (CONFIG_X_SD_ENABLE)
    list(APPEND srcs i2c.c)
endif()

idf_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS include
    EMBED_FILES ../x16/build/net.bin ../x16/build/cfg.prg
)
