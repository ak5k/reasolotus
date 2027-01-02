cmake_minimum_required(VERSION 4.2)

set(USE_GIT_HOOKS ON)
set(INSTALL_AFTER_BUILD ON)
include(common/cmake/prepare.cmake)

project(
    reasolotus
    VERSION ${_version}
    LANGUAGES
        C
        CXX
)

include(common/cmake/reaper-plugin.cmake)
