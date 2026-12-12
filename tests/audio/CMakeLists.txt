# A real SDL output test, outside the SDL-free core suite.
add_executable(nn3d_audio_test device.c)
target_link_libraries(nn3d_audio_test PRIVATE nn3d)
target_compile_options(nn3d_audio_test PRIVATE ${NN3D_WARNINGS})
if(EMSCRIPTEN)
    target_link_options(nn3d_audio_test PRIVATE --no-entry -sMODULARIZE=1
        -sEXPORT_NAME=createAudioTest
        -sEXPORTED_FUNCTIONS=_device_start,_device_poll,_device_repeat,_device_end)
    configure_file(index.html index.html COPYONLY)
else()
    add_test(NAME nn3d_audio_device COMMAND nn3d_audio_test)
    set_tests_properties(nn3d_audio_device PROPERTIES ENVIRONMENT "SDL_AUDIO_DRIVER=dummy"
                         TIMEOUT 15)
endif()
