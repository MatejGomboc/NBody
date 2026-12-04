cmake_minimum_required(VERSION 3.24)

project(NBody LANGUAGES CXX)

set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets)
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
)

set(NBODY_SHADERS gravity positions velocities conserve points_vert points_frag)
set(NBODY_SPV_FILES "")
foreach(shader ${NBODY_SHADERS})
    set(spv_file ${CMAKE_BINARY_DIR}/shaders/${shader}.spv)
    add_custom_command(OUTPUT ${spv_file}
        COMMAND ${SLANGC_EXECUTABLE} -target spirv -o ${spv_file} ${CMAKE_SOURCE_DIR}/shaders/${shader}.slang
        DEPENDS ${CMAKE_SOURCE_DIR}/shaders/${shader}.slang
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
