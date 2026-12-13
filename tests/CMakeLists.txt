# Headless tests: they link only nn3d_core, so they need no window, no GPU,
# and no SDL. The argument is a scratch directory for generated fixtures.

if(EMSCRIPTEN)
    # Check the default stack in every Node and browser test in this directory tree.
    add_link_options(-sSTACK_OVERFLOW_CHECK=2)
endif()

add_executable(nn3d_core_test
    test_main.c
    test_settings.c
    test_mixer.c
    test_replay.c
    test_perf.c
    test_hud.c
    test_menu.c
    test_shadow.c
    test_render_samples.c
    test_color.c
    test_daylight.c
    test_light.c
    test_frame.c
    test_interpolation.c
    test_scene.c
    test_queue.c
    test_scatter.c
    test_timestep.c
    test_input.c
    test_quat.c
    test_ease.c
    test_animation.c
    test_rig.c
    test_camera.c
    test_control.c
    test_control_replay.c
    test_physics.c
    test_terrain.c
    test_particle.c
    test_mesh.c
    test_gltf.c
)
target_compile_definitions(nn3d_core_test PRIVATE NN3D_TEST_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(nn3d_core_test PRIVATE nn3d_core)
target_compile_options(nn3d_core_test PRIVATE ${NN3D_WARNINGS})

# Under Emscripten ctest runs the test with Node. The suites write fixture
# files, so the test alone gets Node's real filesystem. This flag must not
# reach a browser target.
if(EMSCRIPTEN)
    target_link_options(nn3d_core_test PRIVATE -sNODERAWFS=1)
endif()

add_test(NAME nn3d_core_test COMMAND nn3d_core_test ${CMAKE_CURRENT_BINARY_DIR})

if(NN3D_BUILD_EXAMPLES)
    set(spaceship_source "${PROJECT_SOURCE_DIR}/examples/spaceship")
    add_executable(spaceship_pilot_test spaceship/test_pilot.c "${spaceship_source}/pilot.c")
    add_executable(spaceship_course_test spaceship/test_course.c "${spaceship_source}/route.c")
    add_executable(spaceship_windsock_test spaceship/test_wind.c "${spaceship_source}/wind.c")
    foreach(check IN ITEMS spaceship_pilot_test spaceship_course_test spaceship_windsock_test)
        target_include_directories(${check} PRIVATE "${spaceship_source}")
        target_link_libraries(${check} PRIVATE nn3d_core)
        target_compile_options(${check} PRIVATE ${NN3D_WARNINGS} -ffp-contract=off)
    endforeach()
    if(EMSCRIPTEN)
        target_link_options(spaceship_course_test PRIVATE -sNODERAWFS=1)
    endif()
    add_test(NAME spaceship_pilot_test COMMAND spaceship_pilot_test)
    add_test(NAME spaceship_course_test COMMAND spaceship_course_test
        "${CMAKE_CURRENT_BINARY_DIR}/spaceship-course.txt" "${spaceship_source}/assets/route.txt")
    add_test(NAME spaceship_windsock_test COMMAND spaceship_windsock_test)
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

# Replay every tracked OBJ seed and future regression without requiring libFuzzer or Clang.
file(GLOB obj_corpus CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/fuzz/corpus/obj/*.obj")
add_executable(nn3d_obj_corpus_test fuzz/corpus_test.c fuzz/obj_result.c)
target_link_libraries(nn3d_obj_corpus_test PRIVATE nn3d_core)
target_compile_options(nn3d_obj_corpus_test PRIVATE ${NN3D_WARNINGS})
if(EMSCRIPTEN)
    target_link_options(nn3d_obj_corpus_test PRIVATE -sNODERAWFS=1)
endif()
add_test(NAME nn3d_obj_corpus_test COMMAND nn3d_obj_corpus_test ${obj_corpus})

add_executable(nn3d_property_test properties/main.c properties/scene.c
    properties/physics.c properties/math.c)
target_link_libraries(nn3d_property_test PRIVATE nn3d_core)
target_compile_options(nn3d_property_test PRIVATE ${NN3D_WARNINGS} -ffp-contract=off)
# Keep any seed that reveals a defect here so ordinary CTest always replays it.
foreach(seed IN ITEMS 0x13579bdf 0x2468ace1 0xc001d00d)
    add_test(NAME "nn3d_property_${seed}" COMMAND nn3d_property_test ${seed})
endforeach()

add_subdirectory(net)
