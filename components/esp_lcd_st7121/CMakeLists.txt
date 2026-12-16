# Copied from M5Tab5-UserDemo (platforms/tab5/components/esp_lcd_st7121, MIT).
# Modified: removed the espressif/cmake_utilities dependency (package_manager include).
idf_component_register(SRCS "esp_lcd_st7121.c"
                       INCLUDE_DIRS "include"
                       REQUIRES "esp_lcd"
                       PRIV_REQUIRES "esp_driver_gpio")
