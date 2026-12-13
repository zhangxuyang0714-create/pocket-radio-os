set(APP_SRCS
    "app_main.cpp"
    "ambient/ambient_library.cpp"
    "ambient/noise_generator.cpp"
    "ambient/wav_source.cpp"
    "audio/audio_engine.cpp"
    "audio/wav_recorder.cpp"
    "board/board.cpp"
    "board/tca8418_keys.cpp"
    "power/power_manager.cpp"
    "radio/station_store.cpp"
    "radio/icy_mp3_decoder.cpp"
    "synth/preset_store.cpp"
    "synth/synth_engine.cpp"
    "state/app_state.cpp"
    "input/key_router.cpp"
    "storage/sd_manager.cpp"
    "net/wifi_manager.cpp"
    "ui/ui_manager.cpp"
    "ui/screens_ambient.cpp"
    "ui/screens_home.cpp"
    "ui/screens_radio.cpp"
    "ui/screens_recorder.cpp"
    "ui/screens_synth.cpp"
    "ui/screens_settings.cpp"
    "ui/screens_battery.cpp"
    "ui/screens_wifi.cpp"
    "ui/screens_sd.cpp"
)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/ui/font/zh_font.cpp")
    list(APPEND APP_SRCS "ui/font/zh_font.cpp" "ui/font/zh_font_data.c")
else()
    list(APPEND APP_SRCS "ui/font/zh_font_stub.cpp")
endif()

idf_component_register(
    SRCS ${APP_SRCS}
    INCLUDE_DIRS "."
    REQUIRES esp_app_format
        esp_driver_i2s
        esp_driver_sdspi
        esp_driver_spi
        esp_driver_usb_serial_jtag
        esp_http_client
        esp-tls
        mbedtls
        esp_wifi
        esp_netif
        esp_event
        esp_timer
        fatfs
        sdmmc
        nvs_flash
        json
)
