idf_component_register(SRCS "app_main.c" "board.c" "control_model.c" "store.c" "controller.c" "network.c" "web_server.c" "socket_address.c" "ota.c" "ota_policy.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_driver_gpio esp_adc esp_timer esp_system nvs_flash esp_hw_support
                                     esp_wifi esp_netif esp_event lwip esp_http_server json app_update esp_app_format bootloader_support)

target_add_binary_data(${COMPONENT_LIB} "../web/index.html" BINARY RENAME_TO web_index)
target_add_binary_data(${COMPONENT_LIB} "../web/provision.html" BINARY RENAME_TO web_provision)
target_add_binary_data(${COMPONENT_LIB} "../web/update.html" BINARY RENAME_TO web_update)
target_add_binary_data(${COMPONENT_LIB} "../web/style.css" BINARY RENAME_TO web_style)
target_add_binary_data(${COMPONENT_LIB} "../web/common.js" BINARY RENAME_TO web_common)
target_add_binary_data(${COMPONENT_LIB} "../web/app.js" BINARY RENAME_TO web_app)
target_add_binary_data(${COMPONENT_LIB} "../web/setup.js" BINARY RENAME_TO web_setup)
target_add_binary_data(${COMPONENT_LIB} "../web/update.js" BINARY RENAME_TO web_ota)
