# Headless tests: they link only nn3d_core, so they need no window, no GPU,
# and no SDL. The argument is a scratch directory for generated fixtures.

add_executable(nn3d_core_test
    test_main.c
    test_replay.c
    test_perf.c
    test_hud.c
    test_shadow.c
    test_frame.c
    test_interpolation.c
    test_scene.c
    test_timestep.c
    test_input.c
    test_quat.c
    test_camera.c
    test_control.c
    test_physics.c
    test_terrain.c
    test_particle.c
    test_mesh.c
)
target_link_libraries(nn3d_core_test PRIVATE nn3d_core)
target_compile_options(nn3d_core_test PRIVATE ${NN3D_WARNINGS})

# Under Emscripten ctest runs the test with Node. The suites write fixture
# files, so the test alone gets Node's real filesystem. This flag must not
# reach a browser target.
if(EMSCRIPTEN)
    target_link_options(nn3d_core_test PRIVATE -sNODERAWFS=1)
endif()

add_test(NAME nn3d_core_test COMMAND nn3d_core_test ${CMAKE_CURRENT_BINARY_DIR})

# The example's data reader also runs without SDL or a GPU.
if(NN3D_BUILD_EXAMPLES)
    set(rover_source "${PROJECT_SOURCE_DIR}/examples/rover")
    add_executable(rover_course_test "${rover_source}/test_course.c" "${rover_source}/course.c")
    target_link_libraries(rover_course_test PRIVATE nn3d_core)
    target_compile_options(rover_course_test PRIVATE ${NN3D_WARNINGS})
    if(EMSCRIPTEN)
        target_link_options(rover_course_test PRIVATE -sNODERAWFS=1)
    endif()
    add_test(NAME rover_course_test COMMAND rover_course_test
        "${CMAKE_CURRENT_BINARY_DIR}/course-fixture.txt" "${rover_source}/assets/course.txt")
endif()

# A second public core client plays the checked-in input through a small simulation.
add_executable(nn3d_replay_test replay/driver.c)
target_link_libraries(nn3d_replay_test PRIVATE nn3d_core)
target_compile_options(nn3d_replay_test PRIVATE ${NN3D_WARNINGS} -ffp-contract=off)
if(EMSCRIPTEN)
    target_link_options(nn3d_replay_test PRIVATE -sNODERAWFS=1)
endif()
add_test(NAME nn3d_replay_test COMMAND nn3d_replay_test
    "${CMAKE_CURRENT_SOURCE_DIR}/replay/push-jump.nnrp")
