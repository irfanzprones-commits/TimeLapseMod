cmake_minimum_required(VERSION 3.25)  # Geode 6.0.0 itself needs CMake 3.25 and Geode CLI 4.0.0 or newer
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)

project(LevelTimelapse VERSION 0.0.8)

if (NOT DEFINED ENV{GEODE_SDK})
	message(FATAL_ERROR "Define the GEODE_SDK environment variable (path to the Geode SDK, 6.1.0).")
endif()

file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS src/*.cpp)
add_library(${PROJECT_NAME} SHARED ${SOURCES})
target_include_directories(${PROJECT_NAME} PRIVATE src)

add_subdirectory($ENV{GEODE_SDK} ${CMAKE_CURRENT_BINARY_DIR}/geode)
setup_geode_mod(${PROJECT_NAME})

if (WIN32)
	target_link_libraries(${PROJECT_NAME} opengl32)  # glFinish() (P0 benchmark, P5 self-test) and the replay layer's glScissor / glEnable (GL 1.1, exported by opengl32)
endif()
