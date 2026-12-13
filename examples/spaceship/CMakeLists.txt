add_executable(spaceship game.c course.c pilot.c route.c wind.c)
target_link_libraries(spaceship PRIVATE nn3d_main)
target_compile_options(spaceship PRIVATE ${NN3D_WARNINGS} -ffp-contract=off)

set(route "${CMAKE_CURRENT_SOURCE_DIR}/assets/route.txt")
set(cue "${CMAKE_CURRENT_SOURCE_DIR}/assets/switch.wav")
set_property(TARGET spaceship APPEND PROPERTY LINK_DEPENDS "${route}" "${cue}")
if(EMSCRIPTEN)
    set_target_properties(spaceship PROPERTIES SUFFIX ".html")
    target_link_options(spaceship PRIVATE
        "--preload-file=${route}@/assets/route.txt"
        "--preload-file=${cue}@/assets/switch.wav")
else()
    add_custom_command(TARGET spaceship POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:spaceship>/assets"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${route}" "${cue}"
            "$<TARGET_FILE_DIR:spaceship>/assets" VERBATIM)
endif()

if(NN3D_BUILD_TESTS AND NOT EMSCRIPTEN)
    set(checks "${PROJECT_SOURCE_DIR}/tests/spaceship")
    target_compile_definitions(spaceship PRIVATE SPACESHIP_TESTS)
    target_include_directories(spaceship PRIVATE "${checks}" "${CMAKE_CURRENT_SOURCE_DIR}")
    target_sources(spaceship PRIVATE "${checks}/scenario.c" "${checks}/landing.c"
        "${checks}/multiplayer.c" "${checks}/multiplayer_link.c" "${checks}/rewind.c")
    add_test(NAME spaceship_render_test COMMAND spaceship --self-test)
    add_test(NAME spaceship_self_test COMMAND spaceship --flight --self-test)
    add_test(NAME spaceship_grayscale_test COMMAND spaceship --grayscale --self-test)
    add_test(NAME spaceship_multiplayer_test COMMAND spaceship --multiplayer --self-test)
    add_test(NAME spaceship_rewind_test COMMAND spaceship --rewind --self-test)
    set_tests_properties(spaceship_render_test spaceship_self_test spaceship_grayscale_test
        spaceship_multiplayer_test spaceship_rewind_test PROPERTIES LABELS gpu TIMEOUT 30)

    add_executable(spaceship_audio_test "${checks}/test_audio.c")
    target_link_libraries(spaceship_audio_test PRIVATE nn3d)
    target_compile_options(spaceship_audio_test PRIVATE ${NN3D_WARNINGS})
    add_test(NAME spaceship_audio_test COMMAND spaceship_audio_test "${cue}")
    set_tests_properties(spaceship_audio_test PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy")
endif()
