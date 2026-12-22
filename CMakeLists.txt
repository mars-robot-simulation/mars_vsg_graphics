cmake_minimum_required(VERSION 3.10)
project(mars_vsg_graphics)
set(PROJECT_VERSION 1.0)
set(PROJECT_DESCRIPTION "This library provides a 3d visualization through simple interfaces.")

include(FindPkgConfig)
include(CheckIncludeFileCXX)

find_package(lib_manager REQUIRED)
lib_defaults()
define_module_info()

setup_opencv()

include_directories(
      src
)

# set the use of C++17 globally as all examples require it
set(CMAKE_CXX_STANDARD 17)

OPTION(DEPTH_IMAGES "Compile with Depth image support, might not work on all machines" true)
if(DEPTH_IMAGES)
    ADD_DEFINITIONS(-DDEPTH_IMAGES)
endif()

set(USE_VERTEX_BUFFER 1)
if(USE_VERTEX_BUFFER)
    ADD_DEFINITIONS(-DUSE_VERTEX_BUFFER)
endif()

set(DEPENDENCIES
    lib_manager
    mars_interfaces
    cfg_manager
    data_broker
    configmaps
    mars_utils
)

find_package(vsg 1.1.11)

vsg_setup_dir_vars()
vsg_setup_build_vars()

OPTION(XRTEST "Compile with XR Test Support" false)
if(XRTEST)
    ADD_DEFINITIONS(-DXRTEST)
    set(XR_DEPENDENCIES vsgvr)
    find_package(vsgvr)
    find_package(OpenXR)
    find_package(JsonCpp)
    set(XR_LIBS vsgvr::vsgvr)
endif()

find_package(vsgXchange 1.1.7 QUIET)
find_package(vsgQt)

set (QT_USE_QTOPENGL TRUE)
setup_qt()

pkg_check_modules(Dependencies REQUIRED IMPORTED_TARGET ${DEPENDENCIES})

message(${CMAKE_INSTALL_PREFIX})
add_definitions(-DMARS_VSG_GRAPHICS_DEFAULT_RESOURCES_PATH=\"${CMAKE_INSTALL_PREFIX}/share/mars_vsg_graphics\")

set(HEADERS
           src/GraphicsManager.hpp
           src/GraphicsWidget.hpp
           src/GraphicsCamera.hpp
           src/ViewDependentState.hpp
           src/DrawObject.hpp
           src/CameraTrackball.hpp
           src/shader/GraphShader.hpp
           src/shader/ShaderTypes.hpp
           src/gui_helper_functions.hpp
           src/ImageUtils.hpp
           src/xr.hpp
           src/MARSStateGroup.hpp
           src/Grid.hpp
           src/Manipulator.hpp
           src/Bobj.hpp
           src/tsort/tsort.h
)


set(SOURCES
           src/GraphicsManager.cpp
           src/GraphicsWidget.cpp
           src/GraphicsCamera.cpp
           src/ViewDependentState.cpp
           src/DrawObject.cpp
           src/CameraTrackball.cpp
           src/shader/GraphShader.cpp
           src/shader/ShaderTypes.cpp
           src/gui_helper_functions.cpp
           src/ImageUtils.cpp
           src/xr.cpp
           src/MARSStateGroup.cpp
           src/Grid.cpp
           src/Manipulator.cpp
           src/Bobj.cpp
           src/tsort/tsort.cpp
)

if (${USE_QT5})
qt5_wrap_cpp( QT_MOC_HEADER_SRC ${QT_MOC_HEADERS})
else (${USE_QT5})
qt4_wrap_cpp( QT_MOC_HEADER_SRC ${QT_MOC_HEADERS})
endif (${USE_QT5})

#cmake variables
configure_file(${CMAKE_SOURCE_DIR}/config.h.in ${CMAKE_BINARY_DIR}/config.h @ONLY)
include_directories("${CMAKE_BINARY_DIR}")

add_library(${PROJECT_NAME} SHARED ${SOURCES} ${QT_MOC_HEADER_SRC} config.h)

if (${USE_QT5})
set(QT5_TARGETS Qt5::Widgets Qt5::OpenGL)
endif (${USE_QT5})

if(APPLE)
 FIND_LIBRARY(OPENGL_LIBRARY OpenGL)
 SET(APPLE_LIBS ${OPENGL_LIBRARY} -L/opt/local/lib opencv_core opencv_highgui opencv_imgproc opencv_imgcodecs)
endif(APPLE)

if(WIN32)
  if(USE_VERTEX_BUFFER)
    SET(WIN_LIBS glew32 opengl32)
  else(USE_VERTEX_BUFFER)
    SET(WIN_LIBS opengl32)
  endif(USE_VERTEX_BUFFER)
endif(WIN32)

set_target_properties(${PROJECT_NAME} PROPERTIES DEBUG_POSTFIX "")
set_target_properties(${PROJECT_NAME} PROPERTIES RELEASR_POSTFIX "")
set_target_properties(${PROJECT_NAME} PROPERTIES RELWITHDEBINFO_POSTFIX "")

target_link_libraries(${PROJECT_NAME}
    PUBLIC
        PkgConfig::Dependencies
        ${APPLE_LIBS}
        ${WIN_LIBS}
        ${EXTRA_LIBS}
        pthread
        vsg::vsg
        vsgXchange::vsgXchange
        vsgQt::vsgQt
        ${XR_LIBS}
        ${QT5_TARGETS}
)

if(WIN32)
  set(LIB_INSTALL_DIR bin) # .dll are in PATH, like executables
else(WIN32)
  set(LIB_INSTALL_DIR lib)
endif(WIN32)

set(_INSTALL_DESTINATIONS
	RUNTIME DESTINATION bin
	LIBRARY DESTINATION ${LIB_INSTALL_DIR}
	ARCHIVE DESTINATION lib
)

# Install the library
install(TARGETS ${PROJECT_NAME} ${_INSTALL_DESTINATIONS})

# Install headers into mars include directory
install(FILES ${HEADERS} DESTINATION include/${PROJECT_NAME})
install(FILES ${HEADERS_2D} DESTINATION include/${PROJECT_NAME}/2d_objects)
install(FILES ${HEADERS_3D} DESTINATION include/${PROJECT_NAME}/3d_objects)
install(FILES ${HEADERS_WRAPPER} DESTINATION include/${PROJECT_NAME}/wrapper)

# Prepare and install necessary files to support finding of the library
# using pkg-config
list(JOIN DEPENDENCIES " " PKGCONFIG_REQUIRES)
configure_file(configuration/${PROJECT_NAME}.pc.in ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.pc @ONLY)
install(FILES ${CMAKE_BINARY_DIR}/${PROJECT_NAME}.pc DESTINATION lib/pkgconfig)

install(DIRECTORY configuration/mars_vsg DESTINATION configuration/)

#configure_file(configuration/mars_Graphics.in ${CMAKE_BINARY_DIR}/mars_Graphics.yaml @ONLY)
#install(FILES ${CMAKE_BINARY_DIR}/mars_Graphics.yaml DESTINATION configuration/mars_default/)

INSTALL(DIRECTORY resources DESTINATION share/${PROJECT_NAME})
