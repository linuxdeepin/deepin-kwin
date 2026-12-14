#######################################
# Effect

set(showdamage_SOURCES
    main.cpp
    showdamageeffect.cpp
)

kwin4_add_effect_module(showdamage ${showdamage_SOURCES})
target_link_libraries(showdamage PRIVATE
    kwineffects
    kwinglutils

    KF${KF_MAJOR_VERSION}::GlobalAccel
    KF${KF_MAJOR_VERSION}::I18n
)
