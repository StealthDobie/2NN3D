# The rover example. Outside this repository the same file works after
# add_subdirectory(nn3d) or FetchContent: link nn3d_main and nn3d.

add_executable(rover game.c convoy.c convoy_link.c lod.c rollback.c rover.c pause.c demo.c course.c
               selftest.c turf.c windsock.c pennant.c)
target_link_libraries(rover PRIVATE nn3d_main nn3d)
target_compile_options(rover PRIVATE ${NN3D_WARNINGS})
set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/meshes/pennant.gltf")

# Hash the files packaged with this build. The scene itself leads the list in game.c.
file(GLOB_RECURSE replay_assets RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS
    "assets/*.bmp" "assets/*.glb" "assets/*.gltf" "assets/*.json" "assets/*.obj"
    "assets/*.pack" "assets/*.png" "assets/*.wav")
set(replay_paths "")
foreach(asset IN LISTS replay_assets)
    if(NOT asset MATCHES "^assets/[A-Za-z0-9_./-]+$")
        message(FATAL_ERROR "Unsupported replay asset name: ${asset}")
    endif()
    string(APPEND replay_paths "    \"${asset}\",\n")
    set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/${asset}")
endforeach()
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/rover_replay_assets.inc" CONTENT "${replay_paths}")
target_include_directories(rover PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")

# The rover loads assets/ from the directory it runs in.
if(EMSCRIPTEN)
    option(NN3D_ROVER_THIN "Omit the finest crate from Rover's web preload" OFF)
    if(NN3D_ROVER_THIN)
        target_compile_definitions(rover PRIVATE NN3D_ROVER_THIN)
        target_link_options(rover PRIVATE "--exclude-file=*crate-fine.obj")
    endif()
    set_target_properties(rover PROPERTIES SUFFIX ".html")
    set(web_options "${CMAKE_CURRENT_SOURCE_DIR}/web_options.js")
    set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS "${web_options}")
    target_link_options(rover PRIVATE "--pre-js=${web_options}"
        "--preload-file=${CMAKE_CURRENT_SOURCE_DIR}/assets@/assets")
else()
    add_custom_command(TARGET rover POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:rover>/assets
        COMMENT "Copying rover assets beside the executable")
endif()

# Needs a display and a GL context, so it carries the gpu label:
# ctest -LE gpu skips it on a headless machine.
if(NN3D_BUILD_TESTS AND NOT EMSCRIPTEN)
    # An invalid game option also stops startup before a window if the parser regresses.
    add_test(NAME rover_duplicate_actions_test
        COMMAND rover --nn3d-replay unused.nnrp unused.ppm 0,0,5 --invalid-replay-option)
    set_tests_properties(rover_duplicate_actions_test PROPERTIES PASS_REGULAR_EXPRESSION
        "RUNNER_ERR_ARG")
    add_test(NAME rover_compare_test
        COMMAND "${Python3_EXECUTABLE}" -B "${PROJECT_SOURCE_DIR}/tools/compare_runs.py"
            run --spec "${CMAKE_CURRENT_SOURCE_DIR}/compare.json" --binary "$<TARGET_FILE:rover>")
    set_tests_properties(rover_compare_test PROPERTIES LABELS gpu TIMEOUT 360)
    add_test(NAME rover_self_test COMMAND rover --self-test)
    add_test(NAME rover_grayscale_test COMMAND rover --grayscale --self-test)
    add_test(NAME rover_multiplayer_test COMMAND rover --multiplayer --self-test)
    add_test(NAME rover_rewind_test COMMAND rover --rewind --self-test)
    set_tests_properties(rover_self_test rover_grayscale_test rover_multiplayer_test
                         rover_rewind_test
                         PROPERTIES LABELS gpu)
endif()

if(NN3D_BUILD_TESTS AND NOT EMSCRIPTEN)
    add_executable(rover_audio_test audio_test.c)
    target_link_libraries(rover_audio_test PRIVATE nn3d)
    target_compile_options(rover_audio_test PRIVATE ${NN3D_WARNINGS})
    add_test(NAME rover_audio_test COMMAND rover_audio_test
             ${CMAKE_CURRENT_SOURCE_DIR}/assets/switch.wav)
    set_tests_properties(rover_audio_test PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
endif()
