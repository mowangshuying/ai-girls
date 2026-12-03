cmake_minimum_required(VERSION 3.20)

project(AiGirlsGarden VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets)

# FluentUI is deliberately NOT add_subdirectory()'d yet.
#
# The pet is a translucent textured window: it needs no Fluent controls. Linking
# FluentUI::Controls (a STATIC target) would also pull qscintilla (GPL-3) and
# Qt-Advanced-Docking-System into the final binary, and that licensing question
# is still open. Revisit this when the settings window is built; the frameless
# helpers already vendored by the submodule can replace the hand-rolled window
# flags in PetWindow at that point.
qt_add_executable(aigirls-garden
    src/main.cpp
    src/ActionLibrary.cpp
    src/SpriteSheet.cpp
    src/PetWindow.cpp
)

set_target_properties(aigirls-garden PROPERTIES WIN32_EXECUTABLE TRUE)

target_include_directories(aigirls-garden PRIVATE src)
target_link_libraries(aigirls-garden PRIVATE Qt6::Widgets)

if(MSVC)
    # Action ids and runtime log text are Chinese, the sources are UTF-8 without
    # a BOM. Without /utf-8 MSVC reads them in the system code page (GBK here)
    # and every Chinese literal turns into mojibake.
    target_compile_options(aigirls-garden PRIVATE /utf-8)
endif()

# Absolute path of the in-repo assets, so a freshly built exe running from
# build/bin can find res/ without copying 209 MB of WebP anywhere. A res/
# directory next to the executable takes precedence for deployed builds.
target_compile_definitions(aigirls-garden PRIVATE AGG_RESOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/res")
