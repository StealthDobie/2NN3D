option(NN3D_BUILD_FOREST "Build the forest walk (requires Python, NumPy and Pillow)" OFF)
if(NOT NN3D_BUILD_FOREST)
    return()
endif()

find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
set(data "${CMAKE_CURRENT_BINARY_DIR}/station")
set(shaders world.vert sun.frag light.frag screen.vert resolve.frag)
set(files valley.bin scout.bin leaves.png finish.png)
list(TRANSFORM files PREPEND "${data}/")
add_custom_command(OUTPUT ${files}
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/prepare.py" "${data}"
    DEPENDS prepare.py assets/templates.npz assets/Kite07-Lite.glb
    VERBATIM)
foreach(shader IN LISTS shaders)
    configure_file("${shader}" "station/${shader}" COPYONLY)
    list(APPEND files "${data}/${shader}")
endforeach()

add_executable(forest game.c ${files})
target_link_libraries(forest PRIVATE nn3d_main nn3d)
target_compile_options(forest PRIVATE ${NN3D_WARNINGS})
set_property(TARGET forest APPEND PROPERTY LINK_DEPENDS "${files}")
if(EMSCRIPTEN)
    set_target_properties(forest PROPERTIES SUFFIX ".html")
    target_link_options(forest PRIVATE "--preload-file=${data}@/")
else()
    add_custom_command(TARGET forest POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${data}" "$<TARGET_FILE_DIR:forest>"
        VERBATIM)
    if(NN3D_BUILD_TESTS)
        add_test(NAME forest_walk COMMAND forest --self-test forest.ppm walk)
        set_tests_properties(forest_walk PROPERTIES LABELS gpu)
    endif()
endif()
