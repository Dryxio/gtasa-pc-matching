# mp/client: the multiplayer client module, built into the game (mp/README.md). Included by port/linux/CMakeLists.txt
# when GTASA_MP is on. Three parts:
#   - the network core (mp/core, Rust), built by cargo as a static library;
#   - the module itself, plain C++17 with none of the game's compile options;
#   - the bridge, the one file that includes the game's headers, compiled as the game's units are.
target_compile_definitions(gtasa_port_flags INTERFACE GTA_MP)

# the core: cargo decides what to rebuild, so it runs on every build
find_program(CARGO cargo REQUIRED)
set(MP_CORE_LIBRARY ${ROOT}/mp/target/release/libsao_core.a)
add_custom_target(gtasa_mp_core
  COMMAND ${CARGO} build --release --package sao-core --manifest-path ${ROOT}/mp/Cargo.toml
  BYPRODUCTS ${MP_CORE_LIBRARY}
  COMMENT "mp/core (cargo)"
  VERBATIM)

add_library(gtasa_mp_client STATIC ${ROOT}/mp/client/src/client.cpp ${ROOT}/mp/client/src/ui.cpp
  ${ROOT}/mp/client/src/text.cpp ${ROOT}/mp/client/src/script.cpp
  ${ROOT}/mp/client/thirdparty/quickjs/quickjs-amalgam.c)
# QuickJS (mp/client/thirdparty/quickjs) is somebody else's: built without this module's warnings, and without its
# library of files and processes (QJS_BUILD_LIBC), which a display script must not have
set_source_files_properties(${ROOT}/mp/client/thirdparty/quickjs/quickjs-amalgam.c PROPERTIES COMPILE_OPTIONS "-w")
# the interface's fonts (mp/client/assets), read where the sources are unless $GTASA_MP_ASSETS says otherwise
target_compile_definitions(gtasa_mp_client PRIVATE MP_ASSETS_DIR="${ROOT}/mp/client/assets")
# stb_truetype.h (mp/client/thirdparty) is somebody else's: built without this module's warnings
set_source_files_properties(${ROOT}/mp/client/src/text.cpp PROPERTIES COMPILE_OPTIONS "-w")
target_include_directories(gtasa_mp_client PUBLIC ${ROOT}/mp/client/include ${ROOT}/mp/core/include)
set_target_properties(gtasa_mp_client PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(gtasa_mp_client PRIVATE -Wall -Wextra)

add_library(gtasa_mp_bridge OBJECT ${ROOT}/mp/client/src/game_bridge.cpp)
target_link_libraries(gtasa_mp_bridge PRIVATE gtasa_port_flags)
target_include_directories(gtasa_mp_bridge PRIVATE ${ROOT}/mp/core/include ${ROOT}/mp/client/include ${ROOT}/src/Game ${ROOT}/src/RenderWare)
# a test script's "shot" needs the window layer's screenshots (platform/window_sdl2.cpp)
if(SDL2_FOUND)
  target_compile_definitions(gtasa_mp_bridge PRIVATE MP_SCREENSHOTS)
endif()
# as the platform layer's game sources: a source property, so the game's precompiled header comes after the port's
# compatibility header
set_property(SOURCE ${ROOT}/mp/client/src/game_bridge.cpp APPEND PROPERTY COMPILE_OPTIONS ${GAME_CXX_OPTIONS})

# the hooks' header, for the platform layer that calls them
target_include_directories(gtasa_platform PRIVATE ${ROOT}/mp/client/include)
add_dependencies(gta_sa gtasa_mp_core)
target_sources(gta_sa PRIVATE $<TARGET_OBJECTS:gtasa_mp_bridge>)
target_link_libraries(gta_sa PRIVATE gtasa_mp_client ${MP_CORE_LIBRARY})
message(STATUS "Multiplayer: client module (mp/client) on the network core (mp/core)")
