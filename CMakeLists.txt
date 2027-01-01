cmake_minimum_required(VERSION 3.24)
project(HMPCombat VERSION 1.0.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)

add_subdirectory(extern/CommonLibSSE-NG EXCLUDE_FROM_ALL)
include(extern/CommonLibSSE-NG/cmake/CommonLibSSE.cmake)

add_commonlibsse_plugin(${PROJECT_NAME} SOURCES src/main.cpp src/Combat.cpp src/Settings.cpp src/Menu.cpp src/Effects.cpp src/Rewards.cpp src/Diag.cpp src/Guard.cpp src/Sound.cpp)
# Sound.cpp 는 windows.h 를 쓰므로 PCH 제외
set_source_files_properties(src/Sound.cpp PROPERTIES SKIP_PRECOMPILE_HEADERS ON)
target_link_libraries(${PROJECT_NAME} PRIVATE winmm)
target_include_directories(${PROJECT_NAME} PRIVATE src extern/smf)
target_precompile_headers(${PROJECT_NAME} PRIVATE src/PCH.h)
target_compile_options(${PROJECT_NAME} PRIVATE /utf-8 /W4)
target_compile_definitions(${PROJECT_NAME} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
