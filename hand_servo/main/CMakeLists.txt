idf_component_register(SRCS "hand_servo.c" "hand.c" "protocol.c" "secure_link.c" "wifi.c" "wifi_settings.c"
                    INCLUDE_DIRS "."
                    PRIV_REQUIRES esp_driver_mcpwm esp_driver_uart esp_driver_gpio esp_timer nvs_flash
                                  esp_event esp_netif esp_wifi lwip mbedtls)
