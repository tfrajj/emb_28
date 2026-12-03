cmake_minimum_required(VERSION 3.16.0)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(code)

#idf_component_register(SRCS ${app_sources} PRIV_REQUIRES app_trace)