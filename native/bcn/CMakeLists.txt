cmake_minimum_required(VERSION 3.22)
project(gamedeck_bcn CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# newer than what the NDK and Linux distributions ship: DXVK calls the maintenance6 commands
include(FetchContent)
FetchContent_Declare(vulkan_headers
    GIT_REPOSITORY https://github.com/KhronosGroup/Vulkan-Headers.git
    GIT_TAG 952f776f6573aafbb62ea717d871cd1d6816c387) # v1.4.309
FetchContent_GetProperties(vulkan_headers)
if(NOT vulkan_headers_POPULATED)
    FetchContent_Populate(vulkan_headers)
endif()

# the NDK has glslc among its shader tools
find_program(GLSLC glslc HINTS ${ANDROID_NDK}/shader-tools/${ANDROID_HOST_TAG} NO_CMAKE_FIND_ROOT_PATH REQUIRED)

# Compiles a compute shader into a list of words to #include.
function(add_shader output source)
    add_custom_command(
        OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/${output}
        COMMAND ${GLSLC} -fshader-stage=compute --target-env=vulkan1.0 -O -mfmt=num ${ARGN}
                -o ${CMAKE_CURRENT_BINARY_DIR}/${output} ${CMAKE_CURRENT_SOURCE_DIR}/${source}
        DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${source} ${PARTS}
        VERBATIM)
endfunction()

file(GLOB PARTS CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/*.glsl ${CMAKE_CURRENT_SOURCE_DIR}/*.inc
     ${CMAKE_CURRENT_SOURCE_DIR}/places.h)
set(SHADERS)
foreach(shader decode etc2 eac astc)
    add_shader(${shader}.spv.inc ${shader}.comp)
    list(APPEND SHADERS ${CMAKE_CURRENT_BINARY_DIR}/${shader}.spv.inc)
endforeach()
# One target makes them, or those who need them would do so at the same time.
add_custom_target(shaders DEPENDS ${SHADERS})

add_library(gamedeck_bcn SHARED layer.cpp commands.cpp tables.cpp)
add_dependencies(gamedeck_bcn shaders)
target_include_directories(gamedeck_bcn PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${vulkan_headers_SOURCE_DIR}/include)
set_target_properties(gamedeck_bcn PROPERTIES CXX_VISIBILITY_PRESET hidden)
target_compile_options(gamedeck_bcn PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
# the two exported names are also the Vulkan loader's: calls inside the layer must stay inside
target_link_options(gamedeck_bcn PRIVATE -Wl,-Bsymbolic -Wl,--no-undefined -Wl,--exclude-libs,ALL)
target_link_libraries(gamedeck_bcn PRIVATE ${CMAKE_DL_LIBS})

# Loaded into every Windows program on the phone; it has nothing to do with textures but the build.
if(ANDROID)
    add_library(gamedeck_rest SHARED ../rest/rest.cpp)
    target_compile_options(gamedeck_rest PRIVATE -Wall -Wextra)
    target_link_options(gamedeck_rest PRIVATE -Wl,--no-undefined)

    # So does this one: a program of its own that compares the graphics drivers of a phone.
    add_subdirectory(../passes passes)

    # What unpacks the archives a player adds games from.
    add_subdirectory(../archive archive)
endif()

if(NOT ANDROID)
    # what a desktop loader needs to find the layer
    file(GENERATE OUTPUT ${CMAKE_CURRENT_BINARY_DIR}/VkLayer_gamedeck_bcn.json CONTENT [[{
  "file_format_version": "1.0.0",
  "layer": {
    "name": "VK_LAYER_GAMEDECK_bcn",
    "type": "GLOBAL",
    "library_path": "$<TARGET_FILE:gamedeck_bcn>",
    "api_version": "1.3.0",
    "implementation_version": "1",
    "description": "BC1-BC7 on drivers without textureCompressionBC"
  }
}
]])

    add_shader(fetch2d.spv.inc test/fetch.comp)
    add_shader(fetch3d.spv.inc test/fetch.comp -DIMAGE3D)
    add_executable(bcn_test test/test.cpp
        ${CMAKE_CURRENT_BINARY_DIR}/fetch2d.spv.inc ${CMAKE_CURRENT_BINARY_DIR}/fetch3d.spv.inc)
    target_include_directories(bcn_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${vulkan_headers_SOURCE_DIR}/include)
    target_link_libraries(bcn_test PRIVATE vulkan)

    # How close to the blocks comes what stands in for them.
    add_executable(bcn_quality test/quality.cpp tables.cpp)
    add_dependencies(bcn_quality shaders)
    target_include_directories(bcn_quality PRIVATE ${CMAKE_CURRENT_BINARY_DIR} ${vulkan_headers_SOURCE_DIR}/include)
    target_compile_options(bcn_quality PRIVATE -Wall -Wextra -Wno-missing-field-initializers)
    target_link_libraries(bcn_quality PRIVATE vulkan)
endif()
