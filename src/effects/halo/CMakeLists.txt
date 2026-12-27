#######################################
# Effect

set(halo_SOURCES
    main.cpp
    halo.cpp
    halogeometry.cpp
    halo.qrc
)

kwin4_add_effect_module(halo ${halo_SOURCES})
target_link_libraries(halo PRIVATE
    kwin
    kwineffects
    kwinglutils
)
