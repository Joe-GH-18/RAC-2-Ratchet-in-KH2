cmake_minimum_required(VERSION 3.20)
project(kh2_guest LANGUAGES C CXX)
set(OpenRACMod_DIR "${OPENRAC_SDK}/cmake")
find_package(OpenRACMod 1.12 REQUIRED)
openrac_add_mod(kh2_guest MANIFEST openrac-mod.json SOURCES src/mod.cpp src/picture.cpp src/foes.cpp src/upgrades.cpp src/voices.cpp src/hud.cpp src/bodies.cpp)
# The effect meshes (tools/effects_glb.py), props the guest draws (foes.cpp: the shield's arc, a shot's flash).
get_target_property(kh2_guest_package kh2_guest OPENRAC_MOD_PACKAGE_DIR)
add_custom_command(TARGET kh2_guest POST_BUILD
  COMMAND "${CMAKE_COMMAND}" -E copy "${CMAKE_CURRENT_SOURCE_DIR}/data/arc.glb" "${CMAKE_CURRENT_SOURCE_DIR}/data/spark.glb"
          "${CMAKE_CURRENT_SOURCE_DIR}/data/thud.wav"
          "${kh2_guest_package}")
