#######################################
# Effect

set(snow_SOURCES
    main.cpp
    snow.cpp
    snowflake.cpp
    snowsettings.cpp
    snow.qrc
)

kwin4_add_effect_module(snow ${snow_SOURCES})
target_link_libraries(snow PRIVATE
    kwineffects
    kwinglutils

    Qt${QT_MAJOR_VERSION}::Core
    Qt${QT_MAJOR_VERSION}::DBus
    Qt${QT_MAJOR_VERSION}::Gui
)
