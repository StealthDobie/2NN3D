cmake_minimum_required(VERSION 3.16)
project(nn3d C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT APPLE)
    message(FATAL_ERROR "nn3d targets Apple OpenGL 3.2 core.")
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)

add_library(nn_stb third_party/stb_image.c)
target_include_directories(nn_stb PUBLIC third_party)
target_compile_options(nn_stb PRIVATE -w)

set(NN_WARNINGS -Wall -Wextra -Werror -Wconversion -Wshadow)

set(NN_SOURCES
    src/id.c
    src/vec.c
    src/mat.c
    src/path.c
    src/mesh.c
    src/texture.c
    src/shader.c
    src/scene.c
    src/input.c
    src/camera.c
    src/control.c
    src/terrain.c
    src/physics.c
    src/skybox.c
    src/render.c
    src/window.c
    src/demo.c
    src/app.c
)

add_library(nn3d_engine ${NN_SOURCES})
target_include_directories(nn3d_engine PUBLIC include)
target_compile_options(nn3d_engine PRIVATE ${NN_WARNINGS})
target_compile_definitions(nn3d_engine PUBLIC "NN_ASSET_ROOT=\"${CMAKE_SOURCE_DIR}/assets\"")
target_link_libraries(nn3d_engine PUBLIC nn_stb PkgConfig::SDL2 m "-framework OpenGL")

add_custom_target(gen_assets
    COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/gen_assets.py
    WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
)

add_executable(nn3d src/main.c)
target_link_libraries(nn3d PRIVATE nn3d_engine)
target_compile_options(nn3d PRIVATE ${NN_WARNINGS})
add_dependencies(nn3d gen_assets)

add_executable(nn3d_test tests/test_main.c)
target_link_libraries(nn3d_test PRIVATE nn3d_engine)
target_compile_options(nn3d_test PRIVATE ${NN_WARNINGS})
add_dependencies(nn3d_test gen_assets)

enable_testing()
add_test(NAME nn3d_test COMMAND nn3d_test)
