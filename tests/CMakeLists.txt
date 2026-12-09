# Headless tests: they link only nn3d_core, so they need no window, no GPU,
# and no SDL. The argument is a scratch directory for generated fixtures.

add_executable(nn3d_core_test
    test_main.c
    test_frame.c
    test_scene.c
    test_timestep.c
    test_input.c
    test_camera.c
    test_control.c
    test_physics.c
    test_terrain.c
    test_mesh.c
)
target_link_libraries(nn3d_core_test PRIVATE nn3d_core)
target_compile_options(nn3d_core_test PRIVATE ${NN3D_WARNINGS})

add_test(NAME nn3d_core_test COMMAND nn3d_core_test ${CMAKE_CURRENT_BINARY_DIR})
