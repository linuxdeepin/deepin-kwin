#######################################
# Effect

set(rubbery_SOURCES
    main.cpp
    rubbery.cpp
    rubberygeometry.cpp
    rubbery.qrc
)

kwin4_add_effect_module(rubbery ${rubbery_SOURCES})
target_link_libraries(rubbery PRIVATE
    kwin
    kwineffects
    kwinglutils
)
