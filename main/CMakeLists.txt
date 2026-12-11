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
    logbuf.c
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
    config/bt_menu.c
    hid/boot_kb.c
    hid/boot_mouse.c
    hid/hid.c
    hid/ble_hid.c
    bt/ble.c
    cfs/cfs.c
    cfs/cfs_fatfs.c
    usb/hid.c
    usb/usb.c
    usb/msc.c
    dos/dos.c
    dos/vdev.c
    dos/serial_file.c
    dos/url_file.c
    dos/url_name.c
    dos/url_dir.c
    dos/htidx.c
    dos/json_file.c
    dos/jsonq.c
    dos/ftplist.c
    ftp_client.c
    http_client.c
    dos/zip_file.c
    dos/zipr.c
    dos/zinf_tinfl.c
    url_client.c
)

if (CONFIG_X_SD_ENABLE)
    list(APPEND srcs i2c.c)
endif()

idf_component_register(
    SRCS "${srcs}"
    INCLUDE_DIRS include
    EMBED_FILES ../x16/build/net.bin ../x16/build/cfg.prg
)

# webdav.c reads the request state of the HTTP server (chunked uploads)
target_include_directories(${COMPONENT_LIB} PRIVATE
    "${IDF_PATH}/components/esp_http_server/src"
    "${IDF_PATH}/components/esp_http_server/src/port/esp32")
