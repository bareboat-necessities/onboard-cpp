cmake_minimum_required(VERSION 3.18)

project(onboard-cpp
    VERSION 0.4.2
    DESCRIPTION "Onboard on-screen keyboard, ported to C++"
    HOMEPAGE_URL "https://github.com/bareboat-necessities/onboard-cpp"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Build type" FORCE)
endif()

include(GNUInstallDirs)

option(ONBOARD_WITH_X11 "XTest key synthesis and X11 window hints" ON)
option(ONBOARD_WITH_UINPUT "uinput key synthesis (Wayland)" ON)
option(ONBOARD_WITH_LAYER_SHELL "gtk-layer-shell support on Wayland (auto)" ON)
option(ONBOARD_WITH_ATSPI "AT-SPI based auto-show (auto)" ON)
option(ONBOARD_WITH_WAYLAND "Wayland virtual keyboard for characters outside the keymap (auto)" ON)
option(ONBOARD_BUILD_TESTS "Build unit tests" ON)
set(ONBOARD_UDEV_RULES_DIR "lib/udev/rules.d" CACHE STRING "udev rules directory (relative to the prefix)")
set(ONBOARD_MODULES_LOAD_DIR "lib/modules-load.d" CACHE STRING "modules-load.d directory (relative to the prefix)")
set(ONBOARD_PUGIXML_SOURCE_DIR "" CACHE PATH "Build pugixml from this source dir instead of using the system library")

find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK3 REQUIRED IMPORTED_TARGET gtk+-3.0>=3.22)
pkg_check_modules(PANGOCAIRO REQUIRED IMPORTED_TARGET pangocairo)
pkg_check_modules(GDKPIXBUF REQUIRED IMPORTED_TARGET gdk-pixbuf-2.0)
pkg_check_modules(CAIRO REQUIRED IMPORTED_TARGET cairo)
pkg_check_modules(RSVG REQUIRED IMPORTED_TARGET librsvg-2.0>=2.52)
pkg_check_modules(GLIB REQUIRED IMPORTED_TARGET glib-2.0 gio-2.0)

if(ONBOARD_PUGIXML_SOURCE_DIR)
    add_library(pugixml STATIC ${ONBOARD_PUGIXML_SOURCE_DIR}/src/pugixml.cpp)
    target_include_directories(pugixml PUBLIC ${ONBOARD_PUGIXML_SOURCE_DIR}/src)
    set_target_properties(pugixml PROPERTIES POSITION_INDEPENDENT_CODE ON)
    set(PUGIXML_TARGET pugixml)
else()
    find_package(pugixml CONFIG QUIET)
    if(TARGET pugixml::pugixml)
        set(PUGIXML_TARGET pugixml::pugixml)
    elseif(TARGET pugixml)
        set(PUGIXML_TARGET pugixml)
    else()
        pkg_check_modules(PUGIXML REQUIRED IMPORTED_TARGET pugixml)
        set(PUGIXML_TARGET PkgConfig::PUGIXML)
    endif()
endif()

if(ONBOARD_WITH_X11)
    pkg_check_modules(X11 REQUIRED IMPORTED_TARGET x11 xtst xi)
endif()

set(HAVE_LAYER_SHELL OFF)
if(ONBOARD_WITH_LAYER_SHELL)
    pkg_check_modules(LAYER_SHELL IMPORTED_TARGET gtk-layer-shell-0)
    if(LAYER_SHELL_FOUND)
        set(HAVE_LAYER_SHELL ON)
    endif()
endif()

set(HAVE_ATSPI OFF)
if(ONBOARD_WITH_ATSPI)
    pkg_check_modules(ATSPI IMPORTED_TARGET atspi-2)
    if(ATSPI_FOUND)
        set(HAVE_ATSPI ON)
    endif()
endif()

set(ONBOARD_DATA_DIR "${CMAKE_INSTALL_FULL_DATADIR}/onboard-cpp")

set(WARNINGS -Wall -Wextra -Wpedantic -Wno-missing-field-initializers)

# --- core: layout model, loader, themes, keyboard logic (no GTK) -------------
add_library(onboard-core STATIC
    src/core/color_scheme.cpp
    src/core/config.cpp
    src/core/geometry.cpp
    src/core/keyboard.cpp
    src/core/canonical_equivalents.cpp
    src/core/character_palette.cpp
    src/core/layout.cpp
    src/core/layout_loader.cpp
    src/core/lm.cpp
    src/core/log.cpp
    src/core/scanner.cpp
    src/core/theme.cpp
    src/core/tokenizer.cpp
    src/core/unicode_data.cpp
    src/core/unicode_data_tables.cpp
    src/core/util.cpp
    src/core/word_suggestions.cpp
)
target_include_directories(onboard-core PUBLIC src)
target_link_libraries(onboard-core PUBLIC ${PUGIXML_TARGET} PkgConfig::GLIB)
target_compile_options(onboard-core PRIVATE ${WARNINGS})

# --- render: cairo/pango drawing ---------------------------------------------
add_library(onboard-render STATIC
    src/render/drawing.cpp
    src/render/renderer.cpp
)
target_link_libraries(onboard-render PUBLIC onboard-core PkgConfig::PANGOCAIRO PkgConfig::GDKPIXBUF PkgConfig::CAIRO
                      PkgConfig::RSVG)
target_compile_options(onboard-render PRIVATE ${WARNINGS})

# --- platform: keymaps and key synthesis -------------------------------------
add_library(onboard-platform STATIC
    src/platform/keymap_gdk.cpp
    src/platform/key_synth.cpp
    src/platform/physical_keys.cpp
    src/platform/switch_device.cpp
)
target_link_libraries(onboard-platform PUBLIC onboard-core PkgConfig::GTK3)
target_compile_options(onboard-platform PRIVATE ${WARNINGS})
if(ONBOARD_WITH_X11)
    target_sources(onboard-platform PRIVATE src/platform/key_synth_x11.cpp src/platform/click_sim_x11.cpp)
    target_link_libraries(onboard-platform PUBLIC PkgConfig::X11)
    target_compile_definitions(onboard-platform PUBLIC ONBOARD_HAVE_X11=1)
endif()
if(ONBOARD_WITH_UINPUT)
    target_sources(onboard-platform PRIVATE src/platform/key_synth_uinput.cpp src/platform/uinput_pointer.cpp)
    target_compile_definitions(onboard-platform PUBLIC ONBOARD_HAVE_UINPUT=1)
    # Wayland virtual keyboard for characters outside the system keymap
    if(ONBOARD_WITH_WAYLAND)
        pkg_check_modules(WAYLAND_CLIENT IMPORTED_TARGET wayland-client xkbcommon)
        if(WAYLAND_CLIENT_FOUND)
            target_sources(onboard-platform PRIVATE src/platform/wayland_vkbd.cpp)
            target_link_libraries(onboard-platform PUBLIC PkgConfig::WAYLAND_CLIENT)
            target_compile_definitions(onboard-platform PUBLIC ONBOARD_HAVE_WAYLAND_VKBD=1)
        endif()
    endif()
endif()

# --- the application -----------------------------------------------------------
add_executable(onboard-cpp
    src/main.cpp
    src/ui/application.cpp
    src/ui/auto_show.cpp
    src/ui/autostart.cpp
    src/ui/click_sim_overlay.cpp
    src/ui/dbus_service.cpp
    src/ui/hover_click.cpp
    src/ui/icon_palette.cpp
    src/ui/key_popup.cpp
    src/ui/keyboard_window.cpp
    src/ui/scanner_dialog.cpp
    src/ui/settings_dialog.cpp
    src/ui/sound.cpp
    src/ui/spell_checker.cpp
    src/ui/status_icon.cpp
    src/ui/text_context_atspi.cpp
    src/ui/theme_dialog.cpp
    src/ui/window_utils.cpp
)
target_link_libraries(onboard-cpp PRIVATE onboard-render onboard-platform PkgConfig::GTK3 ${CMAKE_DL_LIBS})
target_compile_definitions(onboard-cpp PRIVATE
    ONBOARD_DATA_DIR="${ONBOARD_DATA_DIR}"
    ONBOARD_VERSION="${PROJECT_VERSION}")
target_compile_options(onboard-cpp PRIVATE ${WARNINGS})
if(HAVE_LAYER_SHELL)
    target_link_libraries(onboard-cpp PRIVATE PkgConfig::LAYER_SHELL)
    target_compile_definitions(onboard-cpp PRIVATE ONBOARD_HAVE_LAYER_SHELL=1)
endif()
if(HAVE_ATSPI)
    target_link_libraries(onboard-cpp PRIVATE PkgConfig::ATSPI)
    target_compile_definitions(onboard-cpp PRIVATE ONBOARD_HAVE_ATSPI=1)
endif()

add_executable(onboard-cpp-render tools/render.cpp)
target_link_libraries(onboard-cpp-render PRIVATE onboard-render onboard-platform)
target_compile_definitions(onboard-cpp-render PRIVATE ONBOARD_DATA_DIR="${ONBOARD_DATA_DIR}")

# --- tests -----------------------------------------------------------------------
if(ONBOARD_BUILD_TESTS)
    enable_testing()
    add_executable(onboard-tests tests/test_main.cpp tests/test_core.cpp tests/test_keyboard.cpp
                   tests/test_lm.cpp tests/test_word_suggestions.cpp tests/test_scanner.cpp)
    target_link_libraries(onboard-tests PRIVATE onboard-core)
    target_compile_definitions(onboard-tests PRIVATE ONBOARD_SOURCE_DATA_DIR="${CMAKE_CURRENT_SOURCE_DIR}/data")
    add_test(NAME onboard-tests COMMAND onboard-tests)
endif()

# --- install ---------------------------------------------------------------------
install(TARGETS onboard-cpp onboard-cpp-render RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(DIRECTORY data/layouts data/themes data/emojione data/ui data/sounds data/models DESTINATION ${ONBOARD_DATA_DIR})
install(FILES data/onboard-cpp.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
# Template for the "start at login" option; copy it to /etc/xdg/autostart
# (as onboard-cpp.desktop) to start the keyboard for every user.
install(FILES data/onboard-cpp-autostart.desktop DESTINATION ${ONBOARD_DATA_DIR})
install(FILES data/icons/hicolor/scalable/onboard.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME onboard-cpp.svg)
install(FILES data/icons/hicolor/symbolic/onboard-symbolic.svg
        DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/symbolic/apps RENAME onboard-cpp-symbolic.svg)
foreach(size 16 22 24 32)
    install(FILES data/icons/hicolor/${size}/onboard.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${size}x${size}/apps RENAME onboard-cpp.png)
endforeach()
if(ONBOARD_WITH_UINPUT)
    install(FILES data/72-onboard-cpp-uinput.rules DESTINATION ${ONBOARD_UDEV_RULES_DIR})
    install(FILES data/onboard-cpp-modules.conf DESTINATION ${ONBOARD_MODULES_LOAD_DIR}
            RENAME onboard-cpp.conf)
endif()
install(FILES data/onboard-cpp.1 data/onboard-cpp-render.1 DESTINATION ${CMAKE_INSTALL_MANDIR}/man1)

message(STATUS "onboard-cpp ${PROJECT_VERSION}: X11=${ONBOARD_WITH_X11} uinput=${ONBOARD_WITH_UINPUT} "
               "layer-shell=${HAVE_LAYER_SHELL} atspi=${HAVE_ATSPI} wayland-vkbd=${WAYLAND_CLIENT_FOUND}")
