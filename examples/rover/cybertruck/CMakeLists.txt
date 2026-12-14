find_package(Python3 COMPONENTS Interpreter REQUIRED)
set(NN3D_RANGE_PROPS "" CACHE PATH "Runtime props from make_props.py")
if(NOT EXISTS "${NN3D_RANGE_PROPS}/report.json")
    message(FATAL_ERROR "Generate the 420NN3D props and set NN3D_RANGE_PROPS to their directory")
endif()

add_executable(cybertruck_core range.c)
target_link_libraries(cybertruck_core PRIVATE nn3d_core)
target_compile_options(cybertruck_core PRIVATE ${NN3D_WARNINGS})
target_link_options(cybertruck_core PRIVATE --no-entry -sMODULARIZE=1 -sEXPORT_NAME=RangeEngine
    -sSINGLE_FILE=1 -sALLOW_MEMORY_GROWTH=1 -sENVIRONMENT=web -sSTACK_SIZE=262144
    -sEXPORTED_FUNCTIONS=_malloc,_free -sEXPORTED_RUNTIME_METHODS=HEAPF32,HEAPU32,HEAPU8)
set(page "${CMAKE_CURRENT_BINARY_DIR}/../cybertruck.html")
set(alias "${CMAKE_CURRENT_BINARY_DIR}/../rover.html")
file(GLOB inputs CONFIGURE_DEPENDS "${NN3D_ORBIT_ROOT}/*.js" "${NN3D_RANGE_PROPS}/*-prop.glb")
add_custom_command(OUTPUT "${page}" "${alias}"
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/bundle.py"
        "${NN3D_ORBIT_ROOT}" "${NN3D_RANGE_PROPS}" "$<TARGET_FILE:cybertruck_core>" "${page}"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${page}" "${alias}"
    DEPENDS cybertruck_core bundle.py index.html drive.js terrain.js surface.js cyberwheel.js
        coachwork.js lighting.js style.css ${inputs}
        "${NN3D_ORBIT_ROOT}/vendor/three.min.js" "${NN3D_ORBIT_ROOT}/vendor/LICENSE-three"
        "${PROJECT_SOURCE_DIR}/LICENSE" "${PROJECT_SOURCE_DIR}/third_party/cgltf.h"
        "${PROJECT_SOURCE_DIR}/third_party/stb_image.h"
        "${NN3D_RANGE_PROPS}/report.json"
    VERBATIM)
add_custom_target(cybertruck ALL DEPENDS "${page}" "${alias}")
