# The rover example. Outside this repository the same file works after
# add_subdirectory(nn3d) or FetchContent: link nn3d_main and nn3d.

add_executable(rover game.c convoy.c convoy_link.c lod.c rollback.c rover.c pause.c demo.c course.c
               selftest.c turf.c windsock.c pennant.c neon.c)
target_link_libraries(rover PRIVATE nn3d_main nn3d)
target_compile_options(rover PRIVATE ${NN3D_WARNINGS})
file(GLOB neon_assets CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/neon/*")
set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS ${neon_assets})
set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/meshes/pennant.gltf"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures/terrain.pack"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/neon/road.pack"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/neon/hero.glb")

# The rover loads assets/ from the directory it runs in.
option(NN3D_ROVER_TERRAIN_DETAIL "Use the detailed practice terrain in Rover" OFF)
if(NN3D_ROVER_TERRAIN_DETAIL)
    target_compile_definitions(rover PRIVATE NN3D_ROVER_TERRAIN_DETAIL=1)
    set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures/terrain_detail.png")
endif()

if(EMSCRIPTEN)
    option(NN3D_ROVER_THIN "Omit the finest crate from Rover's web preload" OFF)
    if(NN3D_ROVER_THIN)
        target_compile_definitions(rover PRIVATE NN3D_ROVER_THIN)
        target_link_options(rover PRIVATE "--exclude-file=*crate-fine.obj")
    endif()
    option(NN3D_ROVER_SPLIT_ASSETS "Serve scene-specific assets beside the Rover preload" OFF)
    if(NN3D_ROVER_SPLIT_ASSETS)
        set(terrain_pack "${CMAKE_CURRENT_SOURCE_DIR}/assets/textures/terrain.pack")
        set(neon_dir "${CMAKE_CURRENT_SOURCE_DIR}/assets/neon")
        set(neon_runtime
            course.txt height.bmp world.json road.pack hero.glb road.glb
            arrival.glb relay.glb terminal.glb concrete-base.jpg concrete-normal.jpg
            concrete-arm.png reflection-px.jpg reflection-nx.jpg reflection-py.jpg
            reflection-ny.jpg reflection-pz.jpg reflection-nz.jpg)
        set(practice_manifest "")
        set(neon_manifest "")
        set(neon_sources "")
        set(neon_total 0)
        file(SIZE "${terrain_pack}" terrain_bytes)
        if(terrain_bytes LESS 1 OR terrain_bytes GREATER 65536)
            message(FATAL_ERROR "Rover practice terrain pack exceeds its byte budget")
        endif()
        string(APPEND practice_manifest "['assets/textures/terrain.pack', ${terrain_bytes}]")
        foreach(name IN LISTS neon_runtime)
            set(asset "${neon_dir}/${name}")
            file(SIZE "${asset}" asset_bytes)
            math(EXPR neon_total "${neon_total} + ${asset_bytes}")
            if(asset_bytes LESS 1 OR asset_bytes GREATER 2097152 OR neon_total GREATER 4194304)
                message(FATAL_ERROR "Rover Neon asset exceeds its byte budget: ${name}")
            endif()
            list(APPEND neon_sources "${asset}")
            string(APPEND neon_manifest "['assets/neon/${name}', ${asset_bytes}],")
        endforeach()
        # Recalculate exact limits when a source changes, even when only its contents change.
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
            "${terrain_pack}" ${neon_sources})
        set(web_manifest "${CMAKE_CURRENT_BINARY_DIR}/web_asset_manifest.js")
        file(WRITE "${web_manifest}"
            "const roverPracticeAssets = [${practice_manifest}];\n"
            "const roverNeonAssets = [${neon_manifest}];\n")
        set(web_pack "${CMAKE_CURRENT_SOURCE_DIR}/web_asset_pack.js")
        set_property(TARGET rover APPEND PROPERTY LINK_DEPENDS "${web_pack}" "${web_manifest}")
        target_link_options(rover PRIVATE "--pre-js=${web_manifest}" "--pre-js=${web_pack}"
            "--exclude-file=*terrain.pack" "--exclude-file=*/assets/neon/*")
        add_custom_command(TARGET rover POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:rover>/assets/textures"
                "$<TARGET_FILE_DIR:rover>/assets/neon"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${terrain_pack}" "$<TARGET_FILE_DIR:rover>/assets/textures/"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                ${neon_sources} "$<TARGET_FILE_DIR:rover>/assets/neon/"
            VERBATIM)
    endif()
    if(NOT NN3D_ROVER_TERRAIN_DETAIL)
        target_link_options(rover PRIVATE "--exclude-file=*terrain_detail.png")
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
