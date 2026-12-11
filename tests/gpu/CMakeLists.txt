add_executable(nn3d_gpu_test game.c fixture.c checks.c golden.c)
target_link_libraries(nn3d_gpu_test PRIVATE nn3d_main nn3d)
target_compile_options(nn3d_gpu_test PRIVATE ${NN3D_WARNINGS})

set(fixtures assets/block.obj assets/ridge.obj assets/white.ppm assets/llvmpipe.ppm)
foreach(fixture IN LISTS fixtures)
    configure_file("${fixture}" "${fixture}" COPYONLY)
endforeach()

if(EMSCRIPTEN)
    set_target_properties(nn3d_gpu_test PROPERTIES SUFFIX ".html")
    set(shell "${CMAKE_CURRENT_SOURCE_DIR}/shell.html")
    set_property(TARGET nn3d_gpu_test APPEND PROPERTY LINK_DEPENDS "${shell}")
    foreach(fixture IN LISTS fixtures)
        set_property(TARGET nn3d_gpu_test APPEND PROPERTY LINK_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/${fixture}")
    endforeach()
    target_link_options(nn3d_gpu_test PRIVATE "--shell-file=${shell}"
        "--preload-file=${CMAKE_CURRENT_BINARY_DIR}/assets@/assets")
else()
    add_test(NAME nn3d_gpu_test COMMAND nn3d_gpu_test)
    set_tests_properties(nn3d_gpu_test PROPERTIES LABELS gpu)
endif()
