set(kwin_defaults_dir "${CMAKE_CURRENT_SOURCE_DIR}")
if (NOT BUILD_ON_V25)
    set(kwin_defaults_dir "${CMAKE_CURRENT_SOURCE_DIR}/v20")
endif()

install(FILES
    kdeglobals
    "${kwin_defaults_dir}/kglobalshortcutsrc"
    klaunchrc
    "${kwin_defaults_dir}/kwinrc"
    "${kwin_defaults_dir}/kwinrulesrc"
    DESTINATION ${KDE_INSTALL_CONFDIR}
)

install(FILES
    org.deepin.displayjack.watermark.display.json
    org.deepin.kwin.json
    "${kwin_defaults_dir}/org.kde.kwin.compositing.json"
    org.kde.kwin.cursor.json
    org.kde.kwin.decoration.titlebar.json
    org.kde.kwin.drag.json
    org.kde.kwin.effects.blur.json
    org.kde.kwin.effects.multitaskviewex.json
    org.kde.kwin.effects.snow.json
    org.kde.kwin.eventtracking.json
    org.kde.kwin.icbc.json
    "${kwin_defaults_dir}/org.kde.kwin.logging.json"
    org.kde.kwin.mirrormode.json
    org.kde.kwin.modal.json
    org.kde.kwin.multitaskview.display.json
    org.kde.kwin.switcher.json
    org.kde.kwin.virtualterminal.switch.json
    org.kde.kwin.xwayland.json
    DESTINATION ${CMAKE_INSTALL_DATADIR}/dsg/configs/org.kde.kwin
)

install(FILES
    org.kde.kwin.decoration.appmenu.json
    org.kde.kwin.decoration.titlebar.json
    DESTINATION ${CMAKE_INSTALL_DATADIR}/dsg/configs/org.kde.kwin.decoration
)

install(FILES org.deepin.kwin.json
    DESTINATION ${CMAKE_INSTALL_DATADIR}/deepin-log-viewer/deepin-log.conf.d
)
