# SPDX-License-Identifier: BSD-3-Clause

kwin4_add_effect_module(locatepointer main.cpp locatepointer.cpp)
target_link_libraries(locatepointer PRIVATE
    kwineffects
    KF${KF_MAJOR_VERSION}::GlobalAccel
    KF${KF_MAJOR_VERSION}::I18n
    Qt${QT_MAJOR_VERSION}::DBus
    Qt${QT_MAJOR_VERSION}::Quick
    X11::Xi
)
if (QT_MAJOR_VERSION EQUAL 5)
    target_link_libraries(locatepointer PRIVATE Qt5::X11Extras)
endif()

install(DIRECTORY qml DESTINATION ${KDE_INSTALL_DATADIR}/kwin/effects/locatepointer)
