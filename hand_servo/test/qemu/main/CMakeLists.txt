set(fw "../../../main")
idf_component_register(SRCS "main.c" "${fw}/access.c" "${fw}/commands.c" "${fw}/hand.c" "${fw}/protocol.c"
                            "${fw}/storage.c" "${fw}/web.c" "${fw}/wifi_settings.c"
                    INCLUDE_DIRS "${fw}"
                    EMBED_FILES "${fw}/index.html"
                    PRIV_REQUIRES bootloader_support driver esp_eth esp_event esp_http_server esp_netif esp_timer mbedtls
                                  nvs_flash)
