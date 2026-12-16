idf_component_register(
    SRCS "tab5_board.c" "tab5_display.c"
    INCLUDE_DIRS "include"
    REQUIRES esp_driver_i2c esp_lcd
    PRIV_REQUIRES esp_lcd_ili9881c esp_lcd_st7123 esp_lcd_st7121
                  esp_driver_ppa esp_driver_ledc esp_driver_gpio esp_hw_support esp_mm esp_timer heap log freertos
)
