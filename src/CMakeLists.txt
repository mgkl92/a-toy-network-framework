file(GLOB SRC_FILES ${CMAKE_CURRENT_SOURCE_DIR}/*.cpp)

add_library(mgkl_core SHARED ${SRC_FILES})

target_include_directories(mgkl_core PUBLIC ${CMAKE_SOURCE_DIR}/include)
target_link_libraries(mgkl_core PUBLIC Threads::Threads)

add_library(mgkl::core ALIAS mgkl_core)
