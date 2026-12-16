cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# 水槽の表示の大きさ (build.sh から -D で指定)
#   TAB5_VIEW_1X=0 : 1.5 倍に拡大して 720x720 で表示 (既定)
#   TAB5_VIEW_1X=1 : 拡大せず 480x480 で表示
if(NOT DEFINED TAB5_VIEW_1X)
    set(TAB5_VIEW_1X 0)
endif()
idf_build_set_property(COMPILE_DEFINITIONS "TAB5_VIEW_1X=${TAB5_VIEW_1X}" APPEND)

project(tab5_jellyfish_aquarium)
