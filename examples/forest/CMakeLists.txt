option(NN3D_BUILD_FOREST "Build the forest walk (requires Python, NumPy and Pillow)" OFF)
if(NOT NN3D_BUILD_FOREST)
    return()
endif()

find_package(Python3 3.10 REQUIRED COMPONENTS Interpreter)
set(data "${CMAKE_CURRENT_BINARY_DIR}/station")
set(shaders world.vert sun.frag light.frag screen.vert resolve.frag display.frag)
configure_file(assets/sky/overcast.jpg station/overcast.jpg COPYONLY)
set(maps "${CMAKE_CURRENT_SOURCE_DIR}/assets/materials")
file(GLOB scans CONFIGURE_DEPENDS "${maps}/*.jpg")
add_custom_command(OUTPUT "${data}/material.png" "${data}/detail.png"
    COMMAND "${Python3_EXECUTABLE}" "${maps}/pack.py" "${data}"
    DEPENDS "${maps}/pack.py" ${scans} VERBATIM)
set(NN3D_FOREST_VIEW "${CMAKE_CURRENT_SOURCE_DIR}/view" CACHE PATH
    "Camera-space mesh and texture directory")
add_custom_command(OUTPUT "${data}/hands.bin" "${data}/hands.jpg"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/view/prepare.py"
            "${data}" "${NN3D_FOREST_VIEW}"
    DEPENDS view/prepare.py "${NN3D_FOREST_VIEW}/hands.npz" "${NN3D_FOREST_VIEW}/hands.jpg"
    VERBATIM)
set(files valley.bin scout.bin leaves.png finish.png)
list(TRANSFORM files PREPEND "${data}/")
add_custom_command(OUTPUT ${files}
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/prepare.py" "${data}"
    DEPENDS prepare.py vegetation.py assets/templates.npz assets/Kite07-Lite.glb
            droids/crawler.npz droids/hover.npz
    VERBATIM)
list(APPEND files "${data}/overcast.jpg" "${data}/hands.bin" "${data}/hands.jpg"
                  "${data}/material.png" "${data}/detail.png")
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
        add_test(NAME forest_route COMMAND forest --self-test route.ppm route)
        set_tests_properties(forest_walk forest_route PROPERTIES LABELS gpu)
    endif()
endif()
