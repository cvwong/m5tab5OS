idf_component_register(
    SRCS
        "alarm_service.c"
        "app_main.c"
        "app_alarm.c"
        "app_calc.c"
        "app_camera.c"
        "app_draw.c"
        "app_editor.c"
        "app_files.c"
        "app_media.c"
        "app_print.c"
        "app_remote.c"
        "audio_player.c"
        "app_home.c"
        "app_registry.c"
        "app_share.c"
        "app_settings.c"
        "app_settings_ui.c"
        "app_shell.c"
        "camera_service.c"
        "hosted_init.c"
        "i18n.c"
        "orientation.c"
        "ota_manager.c"
        "photo_viewer.c"
        "power_service.c"
        "print_raster.c"
        "print_service.c"
        "share_service.c"
        "standby.c"
        "ssh_client.c"
        "storage.c"
        "theme.c"
        "time_service.c"
        "usb_printer.c"
        "ui_kit.c"
        "ui_prompt.c"
        "wifi_manager.c"
        "wifi_setup_ui.c"
    INCLUDE_DIRS "."
    REQUIRES
        app_update
        esp_app_format
        esp_event
        esp_hosted
        esp_http_server
        esp_http_client
        esp_driver_jpeg
        esp_driver_ppa
        esp_https_ota
        esp_mm
        esp_netif
        esp_timer
        esp_wifi
        mbedtls
        m5stack_tab5
        nvs_flash
        json
        espressif__esp_video
)

# esp_hosted 2.12.12 calls esp_hosted_init() from a startup constructor. On
# the Tab5 that runs before app_main can power the C6, so the real call is
# deferred by main/hosted_init.c until the Wi-Fi manager allows it.
target_link_options(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_hosted_init")
