cmake_minimum_required(VERSION 3.16)
# 独立 C 消费工程只使用公开头和组件管理器解析的依赖。
set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;../../profiles/deskpet.defaults")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
idf_build_set_property(MINIMAL_BUILD ON)
project(cubee_command_example)
