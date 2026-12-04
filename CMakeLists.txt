cmake_minimum_required(VERSION 3.24)

project(NBody LANGUAGES CXX)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8.3 REQUIRED COMPONENTS Widgets)
find_program(SLANGC_EXECUTABLE slangc REQUIRED)

add_executable(NBody
    main.cpp
    mainwindow.cpp
    mainwindow.h
    mainwindow.ui
    rhiscenewidget.cpp
    rhiscenewidget.h
    nbodysim2d.h
    nbodysim2d.cpp
    fixedpoint.h
    nbodyreference.h
    nbodyreference.cpp
    selfcheck.h
    selfcheck.cpp
    shaderloader.h
    shaderloader.cpp
    simconfig.h
)

set(NBODY_SHADERS predict iterate commit diagnostics points_vert points_frag)
set(NBODY_SPV_FILES "")
foreach(shader ${NBODY_SHADERS})
    set(spv_file ${CMAKE_BINARY_DIR}/shaders/${shader}.spv)
    add_custom_command(OUTPUT ${spv_file}
        COMMAND ${SLANGC_EXECUTABLE} -target spirv -I ${CMAKE_SOURCE_DIR}/shaders -o ${spv_file} ${CMAKE_SOURCE_DIR}/shaders/${shader}.slang
        DEPENDS ${CMAKE_SOURCE_DIR}/shaders/${shader}.slang ${CMAKE_SOURCE_DIR}/shaders/common.slang
        COMMENT "slangc ${shader}.slang -> ${shader}.spv")
    list(APPEND NBODY_SPV_FILES ${spv_file})
endforeach()

add_custom_target(NBodyShaders ALL DEPENDS ${NBODY_SPV_FILES})
add_dependencies(NBody NBodyShaders)
add_custom_command(TARGET NBody POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_BINARY_DIR}/shaders $<TARGET_FILE_DIR:NBody>/shaders)

target_link_libraries(NBody PRIVATE
    Qt6::Widgets
    Qt6::GuiPrivate
)

# Headless checks of the GPU simulation against a CPU double-precision reference (ctest).
enable_testing()
# The checks need a platform plugin with Vulkan (not "offscreen"): wrap them in xvfb-run when available.
find_program(XVFB_RUN_EXECUTABLE xvfb-run)
set(NBODY_TEST_LAUNCHER "")
if(XVFB_RUN_EXECUTABLE)
    set(NBODY_TEST_LAUNCHER ${XVFB_RUN_EXECUTABLE} -a)
endif()
add_test(NAME check_cluster COMMAND ${NBODY_TEST_LAUNCHER} $<TARGET_FILE:NBody> --check --scenario cluster --points 1000 --steps 200 --time-reverse)
add_test(NAME check_cluster_odd_n COMMAND ${NBODY_TEST_LAUNCHER} $<TARGET_FILE:NBody> --check --scenario cluster --points 1531 --steps 50 --seed 7)
add_test(NAME check_app COMMAND ${NBODY_TEST_LAUNCHER} $<TARGET_FILE:NBody> --check --scenario app --points 2048 --steps 100)
