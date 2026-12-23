idf_component_register(SRCS "src/whatsapp_alerts.c" "src/message.c"
                       INCLUDE_DIRS "include"
                       PRIV_INCLUDE_DIRS "src"
                       PRIV_REQUIRES esp_http_client esp_timer mbedtls)
