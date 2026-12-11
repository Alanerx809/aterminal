cmake_minimum_required(VERSION 3.16)
project(moj-shell VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Pobieranie biblioteki nlohmann/json
include(FetchContent)
FetchContent_Declare(
    json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG v3.11.3
    GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(json)

# --- GENEROWANIE embedded.hpp ---
file(READ "${CMAKE_SOURCE_DIR}/sdk/terminal_sdk.hpp" SDK_CONTENT)
if(EXISTS "${CMAKE_SOURCE_DIR}/builtin_plugins/visual_build.cpp")
    file(READ "${CMAKE_SOURCE_DIR}/builtin_plugins/visual_build.cpp" BUILDER_CONTENT)
else()
    set(BUILDER_CONTENT "")
endif()

file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
file(WRITE "${CMAKE_BINARY_DIR}/generated/embedded.hpp"
"#pragma once\n"
"inline constexpr const char* kEmbeddedSdkHeader = R\"EMBED_DELIM(\n${SDK_CONTENT}\n)EMBED_DELIM\";\n"
"inline constexpr const char* kEmbeddedVisualBuild = R\"EMBED_DELIM(\n${BUILDER_CONTENT}\n)EMBED_DELIM\";\n"
)
# --------------------------------

file(GLOB SRC_FILES "src/*.cpp")

add_executable(moj-shell ${SRC_FILES})

# Dodajemy katalog generated/ do ścieżek include
target_include_directories(moj-shell PRIVATE sdk src "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(moj-shell PRIVATE nlohmann_json::nlohmann_json)

if(WIN32)
    target_link_libraries(moj-shell PRIVATE ws2_32)
    set_target_properties(moj-shell PROPERTIES ENABLE_EXPORTS ON)
else()
    target_link_libraries(moj-shell PRIVATE dl pthread)
    set_target_properties(moj-shell PROPERTIES ENABLE_EXPORTS ON)
endif()

if(EXISTS "${CMAKE_SOURCE_DIR}/builtin_plugins/visual_build.cpp")
    add_library(visual_build SHARED builtin_plugins/visual_build.cpp)
    target_include_directories(visual_build PRIVATE sdk)
    set_target_properties(visual_build PROPERTIES PREFIX "")
endif()
