cmake_minimum_required(VERSION 3.14)

project(a-toy-network-framework C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED True)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)

if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Debug CACHE STRING "" FORCE)
endif()

option(ENABLE_ASAN "build with AddressSanitizer" OFF)
option(ENABLE_UBSAN "build with UndefinedBehaviorSanitizer" OFF)
option(ENABLE_TSAN "build with ThreadSanitizer" OFF)

set(_san_enabled 0)
foreach(_opt ENABLE_ASAN ENABLE_UBSAN ENABLE_TSAN)
    if(${_opt})
        math(EXPR _san_enabled "${_san_enabled} + 1")
    endif()
endforeach()
if(_san_enabled GREATER 1)
    message(FATAL_ERROR "ENABLE_ASAN / ENABLE_UBSAN / ENABLE_TSAN are mutually exclusive")
endif()

# milestone tightening: M3 enables -Werror by default
option(ENABLE_WERROR "treat warnings as errors" ON)
add_compile_options(-Wall -Wextra)

if(ENABLE_WERROR)
    add_compile_options(-Werror)
endif()

if(ENABLE_ASAN)
    add_compile_options(-fsanitize=address -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address)
endif()
if(ENABLE_UBSAN)
    add_compile_options(-fsanitize=undefined)
    add_link_options(-fsanitize=undefined)
endif()
if(ENABLE_TSAN)
    add_compile_options(-fsanitize=thread -g)
    add_link_options(-fsanitize=thread)
endif()

find_package(Threads REQUIRED)

enable_testing()

add_subdirectory(src)
add_subdirectory(tls)
add_subdirectory(example)
add_subdirectory(test)
add_subdirectory(bench)
