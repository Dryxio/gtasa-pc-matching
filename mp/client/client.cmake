# mp/client: the multiplayer client module, built into the game (mp/README.md). Included by port/linux/CMakeLists.txt
# when GTASA_MP is on. It is a library of its own, C++17, with none of the game's compile options.
target_compile_definitions(gtasa_port_flags INTERFACE GTA_MP)

add_library(gtasa_mp_client STATIC ${ROOT}/mp/client/src/client.cpp)
target_include_directories(gtasa_mp_client PUBLIC ${ROOT}/mp/client/include)
set_target_properties(gtasa_mp_client PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
target_compile_options(gtasa_mp_client PRIVATE -Wall -Wextra)

# the hooks' header, for the platform layer that calls them
target_include_directories(gtasa_platform PRIVATE ${ROOT}/mp/client/include)
target_link_libraries(gta_sa PRIVATE gtasa_mp_client)
message(STATUS "Multiplayer: client module (mp/client)")
