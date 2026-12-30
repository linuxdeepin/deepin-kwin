add_definitions(-DKWIN_UNIT_TEST)
remove_definitions(-DQT_USE_QSTRINGBUILDER)
add_subdirectory(libkwineffects)
add_subdirectory(libinput)
if (QT_MAJOR_VERSION LESS 6)
add_subdirectory(integration)
add_subdirectory(tabbox)
add_subdirectory(drm)
endif()

########################################################
# Test WindowPaintData
########################################################
set(testWindowPaintData_SRCS test_window_paint_data.cpp)
add_executable(testWindowPaintData ${testWindowPaintData_SRCS})
target_link_libraries(testWindowPaintData kwineffects Qt${QT_MAJOR_VERSION}::Widgets Qt${QT_MAJOR_VERSION}::Test )
add_test(NAME kwin-testWindowPaintData COMMAND testWindowPaintData)
ecm_mark_as_test(testWindowPaintData)

########################################################
# Test VirtualDesktopManager
########################################################
set(testVirtualDesktops_SRCS
    ../src/virtualdesktops.cpp
    test_virtual_desktops.cpp
)
add_executable(testVirtualDesktops ${testVirtualDesktops_SRCS})

target_link_libraries(testVirtualDesktops
    kwin

    Qt${QT_MAJOR_VERSION}::Test
    Qt${QT_MAJOR_VERSION}::Widgets

    KF${KF_MAJOR_VERSION}::ConfigCore
    KF${KF_MAJOR_VERSION}::GlobalAccel
    KF${KF_MAJOR_VERSION}::I18n
    KF${KF_MAJOR_VERSION}::WindowSystem
)
add_test(NAME kwin-testVirtualDesktops COMMAND testVirtualDesktops)
ecm_mark_as_test(testVirtualDesktops)

########################################################
# Test ClientMachine
########################################################
set(testClientMachine_SRCS
    ../src/client_machine.cpp
    test_client_machine.cpp
    xcb_scaling_mock.cpp
)
add_executable(testClientMachine ${testClientMachine_SRCS})
set_target_properties(testClientMachine PROPERTIES COMPILE_DEFINITIONS "NO_NONE_WINDOW")

target_link_libraries(testClientMachine
    Qt${QT_MAJOR_VERSION}::Concurrent
    Qt${QT_MAJOR_VERSION}::Test
    Qt${QT_MAJOR_VERSION}::Widgets

    KF${KF_MAJOR_VERSION}::ConfigCore
    KF${KF_MAJOR_VERSION}::WindowSystem

    XCB::XCB
    XCB::XFIXES

    ${X11_X11_LIB} # to make jenkins happy
)
if (QT_MAJOR_VERSION EQUAL "5")
    target_link_libraries(testClientMachine Qt${QT_MAJOR_VERSION}::X11Extras)
else()
    target_link_libraries(testClientMachine Qt${QT_MAJOR_VERSION}::GuiPrivate)
endif()
add_test(NAME kwin-testClientMachine COMMAND testClientMachine)
ecm_mark_as_test(testClientMachine)

########################################################
# Test XcbWrapper
########################################################
add_executable(testXcbWrapper test_xcb_wrapper.cpp xcb_scaling_mock.cpp)

target_link_libraries(testXcbWrapper
    Qt${QT_MAJOR_VERSION}::Test
    Qt${QT_MAJOR_VERSION}::Widgets

    KF${KF_MAJOR_VERSION}::ConfigCore
    KF${KF_MAJOR_VERSION}::WindowSystem

    XCB::XCB
)
if (QT_MAJOR_VERSION EQUAL "5")
    target_link_libraries(testXcbWrapper Qt${QT_MAJOR_VERSION}::X11Extras)
else()
    target_link_libraries(testXcbWrapper Qt${QT_MAJOR_VERSION}::GuiPrivate)
endif()
add_test(NAME kwin-testXcbWrapper COMMAND testXcbWrapper)
ecm_mark_as_test(testXcbWrapper)

if (XCB_ICCCM_FOUND)
    add_executable(testXcbSizeHints test_xcb_size_hints.cpp xcb_scaling_mock.cpp)
    set_target_properties(testXcbSizeHints PROPERTIES COMPILE_DEFINITIONS "NO_NONE_WINDOW")
    target_link_libraries(testXcbSizeHints
        Qt${QT_MAJOR_VERSION}::Test
        Qt${QT_MAJOR_VERSION}::Widgets

        KF${KF_MAJOR_VERSION}::ConfigCore
        KF${KF_MAJOR_VERSION}::WindowSystem

        XCB::ICCCM
        XCB::XCB
    )
    if (QT_MAJOR_VERSION EQUAL "5")
        target_link_libraries(testXcbSizeHints Qt${QT_MAJOR_VERSION}::X11Extras)
    else()
        target_link_libraries(testXcbSizeHints Qt${QT_MAJOR_VERSION}::GuiPrivate)
    endif()
    add_test(NAME kwin-testXcbSizeHints COMMAND testXcbSizeHints)
    ecm_mark_as_test(testXcbSizeHints)
endif()

########################################################
# Test XcbWindow
########################################################
add_executable(testXcbWindow test_xcb_window.cpp xcb_scaling_mock.cpp)

target_link_libraries(testXcbWindow
    Qt${QT_MAJOR_VERSION}::Test
    Qt${QT_MAJOR_VERSION}::Widgets

    KF${KF_MAJOR_VERSION}::ConfigCore
    KF${KF_MAJOR_VERSION}::WindowSystem

    XCB::XCB
)
if (QT_MAJOR_VERSION EQUAL "5")
    target_link_libraries(testXcbWindow Qt${QT_MAJOR_VERSION}::X11Extras)
else()
    target_link_libraries(testXcbWindow Qt${QT_MAJOR_VERSION}::GuiPrivate)
endif()
add_test(NAME kwin-testXcbWindow COMMAND testXcbWindow)
ecm_mark_as_test(testXcbWindow)

include_directories(${KWin_SOURCE_DIR}/src)

########################################################
# Test OnScreenNotification
########################################################
set(testOnScreenNotification_SRCS
    ../src/input_event_spy.cpp
    ../src/onscreennotification.cpp
    onscreennotificationtest.cpp
)
add_executable(testOnScreenNotification ${testOnScreenNotification_SRCS})

target_link_libraries(testOnScreenNotification
    Qt${QT_MAJOR_VERSION}::DBus
    Qt${QT_MAJOR_VERSION}::Quick
    Qt${QT_MAJOR_VERSION}::Test
    Qt${QT_MAJOR_VERSION}::Widgets # QAction include

    KF${KF_MAJOR_VERSION}::ConfigCore
)

add_test(NAME kwin-testOnScreenNotification COMMAND testOnScreenNotification)
ecm_mark_as_test(testOnScreenNotification)

########################################################
# Test Gestures
########################################################
set(testGestures_SRCS
    ../src/gestures.cpp
    test_gestures.cpp
)
add_executable(testGestures ${testGestures_SRCS})

target_link_libraries(testGestures
    Qt${QT_MAJOR_VERSION}::Test
)

add_test(NAME kwin-testGestures COMMAND testGestures)
ecm_mark_as_test(testGestures)

########################################################
# Test X11 TimestampUpdate
########################################################
add_executable(testX11TimestampUpdate test_x11_timestamp_update.cpp)
target_link_libraries(testX11TimestampUpdate
    KF${KF_MAJOR_VERSION}::CoreAddons
    Qt${QT_MAJOR_VERSION}::Test
    kwin
)
add_test(NAME kwin-testX11TimestampUpdate COMMAND testX11TimestampUpdate)
ecm_mark_as_test(testX11TimestampUpdate)

set(testOpenGLContextAttributeBuilder_SRCS
    ../src/utils/abstract_opengl_context_attribute_builder.cpp
    ../src/utils/egl_context_attribute_builder.cpp
    opengl_context_attribute_builder_test.cpp
)

if (HAVE_EPOXY_GLX)
    set(testOpenGLContextAttributeBuilder_SRCS ${testOpenGLContextAttributeBuilder_SRCS} ../src/backends/x11/standalone/x11_standalone_glx_context_attribute_builder.cpp)
endif()
add_executable(testOpenGLContextAttributeBuilder ${testOpenGLContextAttributeBuilder_SRCS})
target_link_libraries(testOpenGLContextAttributeBuilder epoxy::epoxy Qt${QT_MAJOR_VERSION}::Test)
add_test(NAME kwin-testOpenGLContextAttributeBuilder COMMAND testOpenGLContextAttributeBuilder)
ecm_mark_as_test(testOpenGLContextAttributeBuilder)

set(testXkb_SRCS
    ../src/xkb.cpp
    test_xkb.cpp
)
if (QT_MAJOR_VERSION EQUAL "5")
    qt5_add_dbus_interface(testXkb_SRCS ${CMAKE_SOURCE_DIR}/src/org.freedesktop.DBus.Properties.xml dbusproperties_interface)
else()
    qt_add_dbus_interface(testXkb_SRCS ${CMAKE_SOURCE_DIR}/src/org.freedesktop.DBus.Properties.xml dbusproperties_interface)
endif()

add_executable(testXkb ${testXkb_SRCS})
target_link_libraries(testXkb
    kwin

    Qt${QT_MAJOR_VERSION}::Gui
    Qt${QT_MAJOR_VERSION}::Test
    Qt${QT_MAJOR_VERSION}::Widgets
    Qt${QT_MAJOR_VERSION}::DBus

    KF${KF_MAJOR_VERSION}::ConfigCore
    KF${KF_MAJOR_VERSION}::WindowSystem

    kwineffects

    XKB::XKB
)
if (QT_MAJOR_VERSION EQUAL "5")
    target_link_libraries(testXkb Qt5XkbCommonSupport::Qt5XkbCommonSupport)
else()
    target_link_libraries(testXkb Qt${QT_MAJOR_VERSION}::GuiPrivate)
endif()
add_test(NAME kwin-testXkb COMMAND testXkb)
ecm_mark_as_test(testXkb)

########################################################
# Test FTrace
########################################################
add_executable(testFtrace test_ftrace.cpp)
target_link_libraries(testFtrace
    Qt${QT_MAJOR_VERSION}::Test
    kwin
)
add_test(NAME kwin-testFtrace COMMAND testFtrace)
ecm_mark_as_test(testFtrace)

########################################################
# Test KWin Utils
########################################################
add_executable(testUtils test_utils.cpp)
target_link_libraries(testUtils
    Qt${QT_MAJOR_VERSION}::Test
    kwin
)
add_test(NAME kwin-testUtils COMMAND testUtils)
ecm_mark_as_test(testUtils)

########################################################
# Test mirror mode mapping
########################################################
add_executable(testMirrorModeMapping test_mirror_mode_mapping.cpp)
target_link_libraries(testMirrorModeMapping
    Qt${QT_MAJOR_VERSION}::Test
    kwin
)
add_test(NAME kwin-testMirrorModeMapping COMMAND testMirrorModeMapping)
ecm_mark_as_test(testMirrorModeMapping)

########################################################
# Test mirror mode layout
########################################################
add_executable(testMirrorModeLayout test_mirror_mode_layout.cpp)
target_link_libraries(testMirrorModeLayout
    Qt${QT_MAJOR_VERSION}::Test
    kwin
)
add_test(NAME kwin-testMirrorModeLayout COMMAND testMirrorModeLayout)
ecm_mark_as_test(testMirrorModeLayout)

########################################################
# Test switcher move restore decision
########################################################
add_executable(testSwitcherRestore test_switcher_restore.cpp)
target_link_libraries(testSwitcherRestore
    Qt${QT_MAJOR_VERSION}::Test
)
add_test(NAME kwin-testSwitcherRestore COMMAND testSwitcherRestore)
ecm_mark_as_test(testSwitcherRestore)

########################################################
# Test snow flake motion
########################################################
set(testSnowFlake_SRCS
    ../src/effects/snow/snowflake.cpp
    ../src/effects/snow/snowsettings.cpp
    test_snow_flake.cpp
)
add_executable(testSnowFlake ${testSnowFlake_SRCS})
target_include_directories(testSnowFlake PRIVATE ../src/effects/snow)
target_link_libraries(testSnowFlake
    Qt${QT_MAJOR_VERSION}::Test
)
add_test(NAME kwin-testSnowFlake COMMAND testSnowFlake)
ecm_mark_as_test(testSnowFlake)

########################################################
# Test snow settings mapping and clamping
########################################################
set(testSnowSettings_SRCS
    ../src/effects/snow/snowsettings.cpp
    test_snow_settings.cpp
)
add_executable(testSnowSettings ${testSnowSettings_SRCS})
target_include_directories(testSnowSettings PRIVATE ../src/effects/snow)
target_link_libraries(testSnowSettings
    Qt${QT_MAJOR_VERSION}::Test
)
add_test(NAME kwin-testSnowSettings COMMAND testSnowSettings)
ecm_mark_as_test(testSnowSettings)

########################################################
# Test halo geometry computation
########################################################
set(testHaloGeometry_SRCS
    ../src/effects/halo/halogeometry.cpp
    test_halo_geometry.cpp
)
add_executable(testHaloGeometry ${testHaloGeometry_SRCS})
target_include_directories(testHaloGeometry PRIVATE ../src/effects/halo)
target_link_libraries(testHaloGeometry
    Qt${QT_MAJOR_VERSION}::Test
    Qt${QT_MAJOR_VERSION}::Gui
)
add_test(NAME kwin-testHaloGeometry COMMAND testHaloGeometry)
ecm_mark_as_test(testHaloGeometry)

########################################################
# Test Xwayland display name parsing and socket selection
########################################################
add_executable(testXwaylandDisplay test_xwayland_display.cpp)
target_link_libraries(testXwaylandDisplay
    Qt${QT_MAJOR_VERSION}::Test
    KWinXwaylandCommon
)
add_test(NAME kwin-testXwaylandDisplay COMMAND testXwaylandDisplay)
ecm_mark_as_test(testXwaylandDisplay)

########################################################
# Test virtual backend dmabuf creation
########################################################
add_executable(testVirtualBackendDmabuf test_virtual_backend_dmabuf.cpp)
target_link_libraries(testVirtualBackendDmabuf
    Qt${QT_MAJOR_VERSION}::Test
    kwin
)
add_test(NAME kwin-testVirtualBackendDmabuf COMMAND testVirtualBackendDmabuf)
ecm_mark_as_test(testVirtualBackendDmabuf)

########################################################
# Test OutputTransform
########################################################
add_executable(testOutputTransform output_transform_test.cpp)
target_link_libraries(testOutputTransform
    Qt${QT_MAJOR_VERSION}::Test
    kwin
)
add_test(NAME kwin-testOutputTransform COMMAND testOutputTransform)
ecm_mark_as_test(testOutputTransform)

########################################################
# Test Colorspaces
########################################################
add_executable(testColorspaces test_colorspaces.cpp)
target_link_libraries(testColorspaces
    Qt${QT_MAJOR_VERSION}::Test
    kwin
)
add_test(NAME kwin-testColorspaces COMMAND testColorspaces)
ecm_mark_as_test(testColorspaces)
