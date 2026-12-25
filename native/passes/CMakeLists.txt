# A program that times what games draw most: see passes.cpp.
cmake_minimum_required(VERSION 3.22)
project(gamedeck_passes CXX)

# the NDK has glslc among its shader tools
find_program(GLSLC glslc HINTS ${ANDROID_NDK}/shader-tools/${ANDROID_HOST_TAG} NO_CMAKE_FIND_ROOT_PATH REQUIRED)

set(shaders)
foreach(shader full.vert sprites.vert sprite.frag effect.frag blur.frag)
    add_custom_command(
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${shader}.inc
        COMMAND ${GLSLC} --target-env=vulkan1.0 -O -mfmt=num -o ${CMAKE_CURRENT_BINARY_DIR}/${shader}.inc
                ${CMAKE_CURRENT_SOURCE_DIR}/${shader}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${shader}
        VERBATIM)
    list(APPEND shaders ${CMAKE_CURRENT_BINARY_DIR}/${shader}.inc)
endforeach()

add_executable(gamedeck_passes passes.cpp ${shaders})
target_compile_features(gamedeck_passes PRIVATE cxx_std_17)
target_compile_options(gamedeck_passes PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
target_include_directories(gamedeck_passes PRIVATE ${CMAKE_CURRENT_BINARY_DIR})
target_link_libraries(gamedeck_passes PRIVATE ${CMAKE_DL_LIBS})
if(ANDROID)
    # An APK only takes files that are called like libraries and lie among them.
    set_target_properties(gamedeck_passes PROPERTIES PREFIX lib SUFFIX .so
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_LIBRARY_OUTPUT_DIRECTORY}")
endif()
