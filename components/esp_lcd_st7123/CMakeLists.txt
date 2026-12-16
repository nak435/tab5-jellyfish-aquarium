# Copied from M5Tab5-UserDemo (platforms/tab5/components/m5stack_tab5/esp_lcd_st7123.c, MIT).
idf_component_register(SRCS "esp_lcd_st7123.c"
                       INCLUDE_DIRS "include"
                       REQUIRES "esp_lcd"
                       PRIV_REQUIRES "esp_driver_gpio")
