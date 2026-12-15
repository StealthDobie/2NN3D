# The rover example. Outside this repository the same file works after
# add_subdirectory(nn3d) or FetchContent: link nn3d_main and nn3d.

add_executable(rover game.c convoy.c convoy_link.c lod.c rollback.c rover.c pause.c demo.c course.c
               selftest.c turf.c windsock.c pennant.c truck.c)
target_link_libraries(rover PRIVATE nn3d_main nn3d)
target_compile_options(rover PRIVATE ${NN3D_WARNINGS})
set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/meshes/pennant.gltf"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures/terrain.pack")

# The rover loads assets/ from the directory it runs in.
if(EMSCRIPTEN)
    option(NN3D_ROVER_THIN "Omit the finest crate from Rover's web preload" OFF)
    if(NN3D_ROVER_THIN)
        target_compile_definitions(rover PRIVATE NN3D_ROVER_THIN)
        target_link_options(rover PRIVATE "--exclude-file=*crate-fine.obj")
    endif()
    option(NN3D_ROVER_SPLIT_ASSETS "Serve the terrain shard beside the Rover web preload" OFF)
    if(NN3D_ROVER_SPLIT_ASSETS)
        set(terrain_pack "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures/terrain.pack")
        file(SIZE "${terrain_pack}" terrain_bytes)
        if(terrain_bytes LESS 1)
            message(FATAL_ERROR "Rover practice terrain pack is empty")
        elseif(terrain_bytes GREATER 65536)
            message(FATAL_ERROR "Rover practice terrain pack exceeds its byte budget")
        endif()
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${terrain_pack}")
        set(web_manifest "${CMAKE_CURRENT_BINARY_DIR}/web_asset_manifest.js")
        file(WRITE "${web_manifest}" "const roverTerrainBytes = ${terrain_bytes};\n")
        set(web_pack "${CMAKE_CURRENT_SOURCE_DIR}/web_asset_pack.js")
        set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS "${web_manifest}" "${web_pack}")
        target_link_options(rover PRIVATE "--pre-js=${web_manifest}" "--pre-js=${web_pack}"
            "--exclude-file=*terrain.pack")
        add_custom_command(TARGET rover POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:rover>/assets/textures"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${terrain_pack}" "$<TARGET_FILE_DIR:rover>/assets/textures/terrain.pack"
            VERBATIM)
    endif()
    set_target_properties(rover PROPERTIES SUFFIX ".html")
    set(web_options "${CMAKE_CURRENT_SOURCE_DIR}/web_options.js")
    set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS "${web_options}")
    target_link_options(rover PRIVATE "--pre-js=${web_options}"
        "--preload-file=${CMAKE_CURRENT_SOURCE_DIR}/assets@/assets")

    set(NN3D_ORBIT_ROOT "" CACHE PATH "Local Orbit Rush sources for the Cybertruck demo")
    if(NN3D_ORBIT_ROOT)
        set_target_properties(rover PROPERTIES OUTPUT_NAME "rover-classic")
        add_subdirectory(cybertruck)
        add_dependencies(rover cybertruck)
    endif()
else()
    set(NN3D_CYBERTRUCK_MODEL "${CMAKE_CURRENT_SOURCE_DIR}/assets/meshes/cybertruck.glb"
        CACHE FILEPATH "Native Cybertruck with four unrotated axle pivots, Y up, forward -Z")
    if(NOT EXISTS "${NN3D_CYBERTRUCK_MODEL}")
        message(FATAL_ERROR "Missing Cybertruck GLB: ${NN3D_CYBERTRUCK_MODEL}")
    endif()
    set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS "${NN3D_CYBERTRUCK_MODEL}")
    add_custom_command(TARGET rover POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
                ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:rover>/assets
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NN3D_CYBERTRUCK_MODEL}"
                "$<TARGET_FILE_DIR:rover>/assets/meshes/cybertruck.glb"
        VERBATIM
        COMMENT "Copying rover assets beside the executable")
endif()

# Needs a display and a GL context, so it carries the gpu label:
# ctest -LE gpu skips it on a headless machine.
if(NN3D_BUILD_TESTS AND NOT EMSCRIPTEN)
    add_test(NAME rover_self_test COMMAND rover --self-test)
    add_test(NAME cybertruck_drive_test COMMAND rover --truck-test)
    add_test(NAME rover_low_quality_test COMMAND rover --self-test --quality=low)
    add_test(NAME rover_adaptive_quality_test
        COMMAND rover --quality=auto60 --quality-check --self-test)
    add_test(NAME rover_grayscale_test COMMAND rover --grayscale --self-test)
    add_test(NAME rover_multiplayer_test COMMAND rover --multiplayer --self-test)
    add_test(NAME rover_rewind_test COMMAND rover --rewind --self-test)
    set_tests_properties(cybertruck_drive_test rover_self_test rover_low_quality_test
                         rover_grayscale_test
                         rover_adaptive_quality_test rover_multiplayer_test rover_rewind_test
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
