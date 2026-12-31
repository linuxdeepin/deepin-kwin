# SPDX-License-Identifier: BSD-3-Clause

kwin4_add_effect_module(shakecursor main.cpp shakecursor.cpp shakedetector.cpp)
target_link_libraries(shakecursor PRIVATE kwin kwinglutils)
