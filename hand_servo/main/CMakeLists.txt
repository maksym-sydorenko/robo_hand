idf_component_register(SRCS "hand_servo.c" "access.c" "commands.c" "hand.c" "protocol.c" "secure_link.c"
                            "storage.c" "web.c" "wifi.c" "wifi_settings.c"
                    INCLUDE_DIRS "."
                    EMBED_FILES "index.html"
                    PRIV_REQUIRES bootloader_support esp_driver_gpio esp_driver_mcpwm esp_driver_uart esp_event
                                  esp_http_server esp_netif esp_timer esp_wifi lwip mbedtls nvs_flash)
