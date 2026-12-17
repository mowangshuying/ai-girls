cmake_minimum_required(VERSION 3.20)

project(AiGirls VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOMOC ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)

# Widgets is all the pet's window needs; Network is what the chat page's single
# /chat/completions call runs on (ChatClient); Svg / Charts / Core5Compat are linked
# transitively by FluentUI::Controls, and the imported targets must be visible in
# this directory scope too, otherwise CMake warns that Qt6::Core5Compat does not
# exist while collecting our executable's dependencies.
find_package(Qt6 6.5 REQUIRED COMPONENTS Widgets Network Svg Charts Core5Compat Multimedia)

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
qt_add_executable(ai-girls
    src/main.cpp
    src/ActionLibrary.cpp
    src/SpriteSheet.cpp
    src/Pet.cpp
    src/Pet_fling.cpp
    src/Pet_menu.cpp
    src/Pet_voice.cpp
    src/CliProbes.cpp
    src/HeadMenu.cpp
    src/Behavior.cpp
    src/AiGirls.cpp
    src/SettingsPage.cpp
    src/ModelEditDialog.cpp
    src/AppConfig.cpp
    src/MessageBubble.cpp
    src/ChatClient.cpp
    src/ChatPage.cpp
    src/PetConversation.cpp
    src/PetChatBubble.cpp
    src/ChatMsgEdit.cpp
    src/SendMsgButton.cpp
    src/ActionsPage.cpp
    src/RolePage.cpp
    src/ToolCallChip.cpp
    src/CollapsibleBlock.cpp
    src/AudioRecorder.cpp
    src/AudioPlayer.cpp
    src/VoiceClient.cpp
    src/WebFetcher.cpp
)

set_target_properties(ai-girls PROPERTIES WIN32_EXECUTABLE TRUE)

# The submodule's targets do not export their own header directories, so the two
# folders we actually use have to be spelled out here.
target_include_directories(ai-girls PRIVATE src 3rdparty/FluentUI/controls 3rdparty/FluentUI/utils)
# Both FluentUI targets are listed explicitly: our own translation units call into
# the utility layer directly (FluStyleSheetUtils / FluIconUtils / FluThemeUtils in
# main.cpp and Pet.cpp), so depending on Controls to bring Utils in as a
# PUBLIC transitive link would hide a real, used dependency. Qt6::Network is listed
# for the same reason: src/ChatClient.cpp calls QNetworkAccessManager directly.
# Qt6::Multimedia is the mic capture (AudioRecorder) and the speak-back playback
# (AudioPlayer) behind the bubble's voice controls -- voice in/out of the same
# user-brought model connection, nothing more.
target_link_libraries(ai-girls PRIVATE Qt6::Widgets Qt6::Network Qt6::Multimedia
    winmm FluentUI::Controls FluentUI::Utils)

# The app's own QSS lives in stylesheet/<theme>/, mirroring FluentUI's layout,
# embedded under the same :/stylesheet/ prefix main.cpp probes at startup, so
# FluStyleSheetUtils::setQssByFileName("AiGirls.qss", ...) resolves it
# through the very same dir+theme+filename assembly the FluentUI controls use.
qt_add_resources(ai-girls "appStylesheets"
    PREFIX "/stylesheet"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet"
    FILES
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/light/AiGirls.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/dark/AiGirls.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/atomOneDark/AiGirls.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/light/HeadMenu.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/dark/HeadMenu.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/atomOneDark/HeadMenu.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/light/ChatMsgEdit.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/dark/ChatMsgEdit.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/atomOneDark/ChatMsgEdit.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/light/SendMsgButton.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/dark/SendMsgButton.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/atomOneDark/SendMsgButton.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/light/PetChatBubble.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/dark/PetChatBubble.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/atomOneDark/PetChatBubble.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/light/ToolCallChip.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/dark/ToolCallChip.qss"
        "${CMAKE_CURRENT_SOURCE_DIR}/stylesheet/atomOneDark/ToolCallChip.qss"
)

# The designed app mark (scripts/design_icon.ps1), embedded so windows can
# paint it in their title bar / taskbar button instead of Qt's default.
qt_add_resources(ai-girls "appIcon"
    PREFIX "/app"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/res"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/res/app-icon.png"
)

# UI strings for the settings page language switch. zh-CN is the source
# language (tr() falls back to the literals, no catalog needed); en-US loads
# this compiled catalog. Regenerate after adding visible strings:
#   lupdate -no-obsolete -source-language zh_CN -target-language en_US \
#     src/AiGirls.cpp src/RolePage.cpp src/SettingsPage.cpp src/ModelEditDialog.cpp \
#     src/ChatPage.cpp src/ChatMsgEdit.cpp src/SendMsgButton.cpp src/ActionsPage.cpp \
#     src/MessageBubble.cpp src/ToolCallChip.cpp src/PetChatBubble.cpp src/Pet.cpp src/Pet_voice.cpp \
#     src/PetConversation.cpp src/Pet_menu.cpp src/HeadMenu.cpp -ts i18n/ai-girls_en_US.ts
#   lrelease i18n/ai-girls_en_US.ts -qm i18n/ai-girls_en_US.qm
# THE LIST MUST BE COMPLETE. lupdate only scans the files it is given, and
# -no-obsolete then treats every context it never saw as dead: this command
# silently deleted 55 finished entries once. The fifteen files above are the
# thirteen contexts in the .ts -- adding a class that calls tr() means adding it
# here AND to the same list recorded in AGENTS.md.
qt_add_resources(ai-girls "appI18n"
    PREFIX "/i18n"
    BASE "${CMAKE_CURRENT_SOURCE_DIR}/i18n"
    FILES "${CMAKE_CURRENT_SOURCE_DIR}/i18n/ai-girls_en_US.qm"
)

if(MSVC)
    # Action ids and runtime log text are Chinese, the sources are UTF-8 without
    # a BOM. Without /utf-8 MSVC reads them in the system code page (GBK here)
    # and every Chinese literal turns into mojibake.
    target_compile_options(ai-girls PRIVATE /utf-8)
endif()

# Absolute path of the in-repo assets, so a freshly built exe running from
# build/bin can find res/ without copying 209 MB of WebP anywhere. A res/
# directory next to the executable takes precedence for deployed builds.
target_compile_definitions(ai-girls PRIVATE AIG_RESOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}/res")

# One source of truth for the version string: the runtime (QCoreApplication
# version, --version) and the PE version resource below both read
# PROJECT_VERSION, so the file metadata can never drift from the app.
target_compile_definitions(ai-girls PRIVATE AIG_APP_VERSION="s${PROJECT_VERSION}")

if(WIN32)
    # exe icon + PE version metadata. res/app.ico is the original designed
    # mark (flower + smiley on a purple tile), regenerated deterministically by
    # scripts/design_icon.ps1 and committed, so the build itself needs no image
    # tooling. scripts/make_icon.ps1 stays as the sprite-frame crop pipeline.
    enable_language(RC)
    set(AIG_APP_ICO "${CMAKE_CURRENT_SOURCE_DIR}/res/app.ico")
    configure_file(res/versioninfo.rc.in "${CMAKE_CURRENT_BINARY_DIR}/res/versioninfo.rc" @ONLY)
    target_sources(ai-girls PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/res/versioninfo.rc")
endif()

# ---- unit tests: pure decision logic only (docs/ai-girls-design.md §12.3) ------------
# Deliberately NOT include(CTest): that pulls in CTestConfig/DashboardSubmit.
enable_testing()

# A new suite needs no edit here: drop tests/tst_<module>.cpp in place, declare
# `int tst_<module>();` and add one kSuites row in tests/main.cpp. CONFIGURE_DEPENDS
# re-globs on the next build. The same file names are handed to the driver as a
# '|'-separated list ('|' because CMake would eat ';' as a list separator) so it
# can compare its explicit registry against what was really compiled -- an
# unregistered suite then fails the run with exit code 3 instead of never running.
file(GLOB AIG_TEST_SRC CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/tst_*.cpp")
set(AIG_TEST_SRC_NAMES "")
foreach(aig_test_src IN LISTS AIG_TEST_SRC)
    get_filename_component(aig_test_name "${aig_test_src}" NAME)
    list(APPEND AIG_TEST_SRC_NAMES "${aig_test_name}")
endforeach()
string(REPLACE ";" "|" AIG_TEST_SRC_MANIFEST "${AIG_TEST_SRC_NAMES}")

add_executable(ai-girls-tests
    tests/main.cpp
    ${AIG_TEST_SRC}
    # The only application translation units behind the suites.  Both are Qt6::Core
    # only (Behavior.cpp needs QDate, ActionLibrary.cpp needs QJson/QCryptographicHash),
    # so the test target still does not pull in QtGui/QtWidgets, the FluentUI static
    # libs, or any sprite decoding.  Everything else the suites exercise is header-only.
    src/Behavior.cpp
    src/ActionLibrary.cpp)
set_target_properties(ai-girls-tests PROPERTIES
    WIN32_EXECUTABLE FALSE          # console subsystem, otherwise ASSERTS= is invisible
    AUTOMOC OFF AUTORCC OFF AUTOUIC OFF
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
target_include_directories(ai-girls-tests PRIVATE src)
# Qt6::Core only, and only for qEnvironmentVariableIntValue (AIG_TEST_MIN_PASS):
# no suite is a QObject and the harness is plain C++, which is why AUTOMOC is off
# and why Qt6::Test is not linked. Add Qt6::Gui the day a suite includes
# src/SpriteSheet.h (its line 3 is #include <QImage>), and Qt6::Widgets only if
# one ever includes src/Pet.h (its line 12 is #include <QWidget>).
# src/Behavior.h and src/ActionLibrary.h need nothing beyond Core.
target_link_libraries(ai-girls-tests PRIVATE Qt6::Core)
target_compile_definitions(ai-girls-tests PRIVATE AIG_TEST_SOURCES="${AIG_TEST_SRC_MANIFEST}")
if(MSVC)
    # /utf-8 is set per target above, so this target does NOT inherit it. Without
    # it MSVC reads these UTF-8-without-BOM sources in the system code page (GBK
    # here) and every Chinese literal -- the doc reference, the action ids a
    # semantics suite compares against -- turns into mojibake, up to error C2001.
    target_compile_options(ai-girls-tests PRIVATE /utf-8)
endif()

# Multi-config generators append the configuration to RUNTIME_OUTPUT_DIRECTORY, so
# the real artefact is build/tests/Debug/ai-girls-tests.exe (same extra layer as
# the app's build/bin/Debug/ai-girls.exe), kept out of bin/ and out of the release
# package. Running it by hand needs C:\Qt\6.9.0\msvc2022_64\bin on PATH.
#
# Vendored 3rdparty/cmark gates its own add_test() entries behind
# if(BUILD_TESTING) (cmark/CMakeLists.txt), and 3rdparty/FluentUI/3rdparty/
# CMakeLists.txt sets BUILD_TESTING OFF, so cmark contributes zero tests here —
# `ctest -N` on this build lists exactly one, aig_unit. Selecting by name is
# kept as a defensive habit for whatever gets vendored later:
#   ctest --test-dir build -C Debug -R aig_ --output-on-failure
add_test(NAME aig_unit COMMAND ai-girls-tests)
