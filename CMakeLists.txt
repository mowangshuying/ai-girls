cmake_minimum_required(VERSION 3.20)

project(AiGirlsGarden VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Widgets is all the pet itself needs; Svg / Charts / Core5Compat are linked
# transitively by FluentUI::Controls, and the imported targets must be visible in
# this directory scope too, otherwise CMake warns that Qt6::Core5Compat does not
# exist while collecting our executable's dependencies.
find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Svg Charts Core5Compat)

# FluentUI is used for the pet's context menu (FluMenu / FluAction).
#
# EXCLUDE_FROM_ALL keeps the submodule's own examples/Gallery out of the default
# build: only the targets we actually link get compiled.
set(BUILD_GALLERY OFF CACHE BOOL "" FORCE)
set(BUILD_PYTHON_BINDINGS OFF CACHE BOOL "" FORCE)
add_subdirectory(3rdparty/FluentUI EXCLUDE_FROM_ALL)

# LICENSE NOTE (accepted deliberately, see AGENTS.md "合规红线"): FluentUI::Controls
# is a STATIC target that PUBLIC-links qscintilla (GPL-3) and
# Qt-Advanced-Docking-System (LGPL-2.1), so both end up inside this executable
# even though the menu code itself references neither of them.
qt_add_executable(aigirls-garden
    src/main.cpp
    src/ActionLibrary.cpp
    src/SpriteSheet.cpp
    src/Pet.cpp
    src/HeadMenu.cpp
    src/Behavior.cpp
    src/AiGirlsGarden.cpp
    src/SettingsPage.cpp
)

set_target_properties(aigirls-garden PROPERTIES WIN32_EXECUTABLE TRUE)

# The submodule's targets do not export their own header directories, so the two
# folders we actually use have to be spelled out here.
target_include_directories(aigirls-garden PRIVATE src 3rdparty/FluentUI/controls 3rdparty/FluentUI/utils)
# Both FluentUI targets are listed explicitly: our own translation units call into
# the utility layer directly (FluStyleSheetUtils / FluIconUtils / FluThemeUtils in
# main.cpp and Pet.cpp), so depending on Controls to bring Utils in as a
# PUBLIC transitive link would hide a real, used dependency.
target_link_libraries(aigirls-garden PRIVATE Qt6::Widgets FluentUI::Controls FluentUI::Utils)

# The app's own QSS lives in stylesheet/<theme>/, mirroring FluentUI's layout,
# embedded under the same :/stylesheet/ prefix main.cpp probes at startup, so
# FluStyleSheetUtils::setQssByFileName("AiGirlsGarden.qss", ...) resolves it
# through the very same dir+theme+filename assembly the FluentUI controls use.
qt_add_resources(aigirls-garden "appStylesheets"
    PREFIX "/stylesheet"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet"
    FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/light/AiGirlsGarden.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/dark/AiGirlsGarden.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/atomOneDark/AiGirlsGarden.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/light/HeadMenu.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/dark/HeadMenu.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/atomOneDark/HeadMenu.qss"
)

# The designed app mark (scripts/design_icon.ps1), embedded so windows can
# paint it in their title bar / taskbar button instead of Qt's default.
qt_add_resources(aigirls-garden "appIcon"
    PREFIX "/app"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/winres"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/winres/app-icon.png"
)

# UI strings for the settings page language switch. zh-CN is the source
# language (tr() falls back to the literals, no catalog needed); en-US loads
# this compiled catalog. Regenerate after adding visible strings:
#   lupdate src/AiGirlsGarden.cpp src/SettingsPage.cpp -ts i18n/ai-girls-garden_en_US.ts
#   lrelease i18n/ai-girls-garden_en_US.ts -qm i18n/ai-girls-garden_en_US.qm
qt_add_resources(aigirls-garden "appI18n"
    PREFIX "/i18n"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/i18n"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/i18n/ai-girls-garden_en_US.qm"
)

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

# One source of truth for the version string: the runtime (QCoreApplication
# version, --version) and the PE version resource below both read
# PROJECT_VERSION, so the file metadata can never drift from the app.
target_compile_definitions(aigirls-garden PRIVATE AGG_APP_VERSION="${PROJECT_VERSION}")

if(WIN32)
    # exe icon + PE version metadata. winres/app.ico is the original designed
    # mark (flower + smiley on a purple tile), regenerated deterministically by
    # scripts/design_icon.ps1 and committed, so the build itself needs no image
    # tooling. scripts/make_icon.ps1 stays as the sprite-frame crop pipeline.
    enable_language(RC)
    set(AGG_APP_ICO "${CMAKE_CURRENT_SOURCE_DIR}/winres/app.ico")
    configure_file(winres/versioninfo.rc.in "${CMAKE_CURRENT_BINARY_DIR}/winres/versioninfo.rc" @ONLY)
    target_sources(aigirls-garden PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/winres/versioninfo.rc")
endif()
