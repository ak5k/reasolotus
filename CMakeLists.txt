cmake_minimum_required(VERSION 4.2)

include(common/cmake/prepare.cmake)

project(
    reasolotus
    VERSION ${_version}
    LANGUAGES
        C
        CXX
)

include(common/cmake/reaper-plugin.cmake)
