# LUNA 2026
cmake_minimum_required(VERSION 3.13)

include($ENV{PS2SDK}/ps2dev.cmake)

project(luna C ASM)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Executable name
set(EE_BIN "luna_unc.elf")
set(EE_BIN_PKD "luna.elf")
# Diagnostics are restored only through the ignored local development patch.
if(ENABLE_PRINTF)
  message(FATAL_ERROR "Diagnostics are local-only. Configure production with ENABLE_PRINTF=OFF.")
endif()
option(LUNA_EMULATOR_BUILD "Enable behavior used only by emulator test builds" OFF)
option(LUNA_CAMERA_ANIMATIONS "Enable camera animations in library views" ON)
option(LUNA_CAMERA_LIST_TURN "Turn the selected cover from List into Collections" ON)
option(LUNA_CAMERA_ORBIT_TRANSITION "Move Collections covers into Orbit" ON)
# Discard retired switches when reusing a build directory.
unset(LUNA_ENABLE_PSXCORE CACHE)
unset(LUNA_CORE_LAYOUT CACHE)
if(NOT LUNA_EMULATOR_BUILD AND NOT EXISTS "${CMAKE_CURRENT_BINARY_DIR}/luna_core_layout.h")
  message(FATAL_ERROR "Generate the hardware core layout with tools/build-luna-psxcore.sh.")
endif()
if(LUNA_PSXCORE_DEVELOPMENT)
  message(FATAL_ERROR "The development launch harness is local-only and is not part of production.")
endif()
set(LUNA_PSXCORE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../psxcore" CACHE PATH
    "Path to the PSXCore source checkout")

if(NOT EXISTS "${LUNA_PSXCORE_SOURCE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "Fetch the pinned dependencies using tools/fetch-dependencies.py.")
endif()
add_subdirectory("${LUNA_PSXCORE_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/psxcore")

# Source files
set(SOURCES
    src/main.c
    src/common.c
    src/core_paths.c
    src/apps.c
    src/igr_return.c
    src/quick_play.c
    src/rocket_favorites.c
    src/rocket_cover_cache.c
    src/runtime_locks.c
    src/options.c
    src/display.c
    src/cheats.c
    src/cheat_storage.c
    src/favorites.c
    src/neutrino.c
    src/opl_ata.c
    src/opl_logo.c
    src/opl_pfs_vmc.c
    src/opl_vmc.c
    src/target.c
    src/storage.c
    src/forwarder.c
    src/homebrew_elf.c
    src/homebrew_launch.c
    src/homebrew_transfer.S

    # UI
    src/ui/animation.c
    src/genres.c
    src/ui/genres_menu.c
    src/ui/psnow_genre_model.c
    src/ui/psnow_genre_render.c
    src/ui/psnow_ring_art.S
    src/ui/gui.c
    src/ui/file_manager.c
    src/ui/ring_menu.c
    src/ui/cube_menu.c
    src/ui/nexus_scrollbar.S
    src/ui/appearance_menu.c
    src/ui/file_browser.c
    src/ui/file_operations.c
    src/ui/text_file.c
    src/vmc_create.c
    src/vmc_storage.c
    src/save_title.c
    src/save_reader.c
    src/save_vmc.c
    src/save_physical.c
    src/ui/options_menu.c
    src/ui/game_options.c
    src/ui/graphics.c
    src/ui/display_menu.c
    src/ui/texture_budget.c
    src/ui/handoff.c
    src/ui/ambient.c
    src/ui/worker_lifecycle.c
  src/ui/navigation.c
  src/ui/case_page.c
  src/ui/view_state.c
  src/ui/appearance.c
  src/ui/art_cache.c
  src/ui/collection_art.c
  src/ui/collection_frame.c
  src/ui/collection_frame_asset.S
    src/ui/view_classic.c
    src/ui/view_collection.c
    src/ui/collection_v2_pose.c
    src/ui/view_collection_v2.c
  src/ui/view_orbit.c
  src/ui/view_3d.c
  src/ui/view_scroll.c
  src/ui/ambient_orbs.c
  src/ui/neo.c
  src/ui/wallpapers.c
  src/ui/nexus_atmosphere.c
  src/ui/nexus_atmosphere_asset.S
  src/ui/underground.c
  src/ui/underground_art.S
  src/ui/save_card_art.S
  src/ui/space_flight.c
    src/ui/pad.c

    # Devices
    src/devices/init.c
    src/devices/devices.c
    src/devices/mmce.c
    src/devices/udpfs.c
    src/devices/bdm.c
    src/devices/iso.c
    src/devices/hdl.c
    src/devices/title_id.c
)

include(irx.cmake)

# Use a release name only on that release. Between tags, identify the actual checkout.
find_package(Git QUIET)
if(DEFINED LUNA_RELEASE_VERSION AND NOT LUNA_RELEASE_VERSION STREQUAL "")
  set(GIT_VERSION "${LUNA_RELEASE_VERSION}")
elseif(GIT_FOUND)
  # The checkout is owned by the runner on bind-mounted CI builds.
  get_filename_component(LUNA_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
  execute_process(
        COMMAND ${GIT_EXECUTABLE} -c "safe.directory=${LUNA_REPO_ROOT}"
                describe --always --dirty --tags --match "v[0-9]*" --abbrev=7
        OUTPUT_VARIABLE GIT_VERSION
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
    )
  string(REGEX REPLACE "^v.*-[0-9]+-g([0-9a-f]+(-dirty)?)$" "\\1" GIT_VERSION "${GIT_VERSION}")
endif()
if(NOT GIT_VERSION)
  set(GIT_VERSION "local")
endif()

set_property(SOURCE src/ui/graphics.c APPEND PROPERTY COMPILE_DEFINITIONS GIT_VERSION="${GIT_VERSION}")
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/luna-version" CONTENT "${GIT_VERSION}\n")

if(LUNA_EMULATOR_BUILD)
  add_definitions(-DLUNA_EMULATOR_BUILD)
  configure_file(${CMAKE_CURRENT_SOURCE_DIR}/assets/ambient.adp
                 ${CMAKE_CURRENT_BINARY_DIR}/ambient.adp COPYONLY)
else()
  set_property(SOURCE src/core_paths.c APPEND PROPERTY INCLUDE_DIRECTORIES "${CMAKE_CURRENT_BINARY_DIR}")
endif()

# Create the main executable
add_executable(${EE_BIN} ${SOURCES})
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(atmosphere_source "${CMAKE_CURRENT_SOURCE_DIR}/assets/nexus-wallpaper")
set(atmosphere_packer "${CMAKE_CURRENT_SOURCE_DIR}/../tools/pack-atmosphere.py")
set(atmosphere_bin "${CMAKE_CURRENT_BINARY_DIR}/atmosphere.bin")
add_custom_command(OUTPUT "${atmosphere_bin}"
    COMMAND "${Python3_EXECUTABLE}" "${atmosphere_packer}" "${atmosphere_source}" "${atmosphere_bin}"
    DEPENDS "${atmosphere_packer}" "${atmosphere_source}/space_layer1.tm2"
            "${atmosphere_source}/space_layer3.tm2" "${atmosphere_source}/cloud_pattern_0000.raw"
    VERBATIM
)
set_source_files_properties(src/ui/nexus_atmosphere_asset.S PROPERTIES
    COMPILE_OPTIONS "-Wa,-I${CMAKE_CURRENT_BINARY_DIR}"
    OBJECT_DEPENDS "${atmosphere_bin}"
)
set_source_files_properties(src/ui/psnow_ring_art.S PROPERTIES
    COMPILE_OPTIONS "-Wa,-I${CMAKE_CURRENT_SOURCE_DIR}"
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/psnow-ring.t8z;${CMAKE_CURRENT_SOURCE_DIR}/assets/psnow-small-ring.t8z"
)
set_source_files_properties(src/ui/nexus_scrollbar.S PROPERTIES
    COMPILE_OPTIONS "-Wa,-I${CMAKE_CURRENT_SOURCE_DIR}/assets/nexus"
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/nexus/scrbar1.tm2;${CMAKE_CURRENT_SOURCE_DIR}/assets/nexus/scrbar2.tm2;${CMAKE_CURRENT_SOURCE_DIR}/assets/nexus/scrbar3.tm2"
)
set_source_files_properties(src/ui/collection_frame_asset.S PROPERTIES
    COMPILE_OPTIONS "-Wa,-I${CMAKE_CURRENT_SOURCE_DIR}/assets/nexus"
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/nexus/PS1-Template.png"
)
set_source_files_properties(src/ui/save_card_art.S PROPERTIES
    COMPILE_OPTIONS "-Wa,-I${CMAKE_CURRENT_SOURCE_DIR}/assets"
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/memory-cards.t8z"
)
set_source_files_properties(src/ui/underground_art.S PROPERTIES
    COMPILE_OPTIONS "-Wa,-I${CMAKE_CURRENT_SOURCE_DIR}/assets/underground"
    OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/assets/underground/background.t8z;${CMAKE_CURRENT_SOURCE_DIR}/assets/underground/frame.t8z;${CMAKE_CURRENT_SOURCE_DIR}/assets/underground/logo.t8z"
)
if(LUNA_CAMERA_ANIMATIONS)
  target_sources(${EE_BIN} PRIVATE src/ui/luna_motion.c src/ui/camera_transitions.c)
  target_compile_definitions(${EE_BIN} PRIVATE LUNA_CAMERA_ANIMATIONS=1
    LUNA_CAMERA_LIST_TURN=$<BOOL:${LUNA_CAMERA_LIST_TURN}>
    LUNA_CAMERA_ORBIT_TRANSITION=$<BOOL:${LUNA_CAMERA_ORBIT_TRANSITION}>)
endif()

set(LUNA_PSXCORE_RETURN_PATH "mc0:/APP_LUNA/luna.elf" CACHE STRING "PSXCore in-game return path")
target_sources(${EE_BIN} PRIVATE
    src/psxcore_launch.c src/psxcore_transfer.c src/psxcore_transfer.S
    src/psxcore_library.c src/psxcore_title.c src/psxcore_vmc.c
    src/psxcore_discset.c src/psxcore_discset_io.c)
target_link_libraries(${EE_BIN} PSXCore::core)
target_compile_definitions(${EE_BIN} PRIVATE LUNA_PSXCORE_RETURN_PATH="${LUNA_PSXCORE_RETURN_PATH}")

# Favor size for storage and setup. Keep speed optimizations for the UI,
# artwork, and low-level handoffs. Only select LUNA's own C sources.
get_target_property(LUNA_SIZE_SOURCES ${EE_BIN} SOURCES)
list(FILTER LUNA_SIZE_SOURCES INCLUDE REGEX "^src/(devices/)?[^/]+[.]c$")
list(REMOVE_ITEM LUNA_SIZE_SOURCES
    src/neutrino.c src/homebrew_launch.c src/psxcore_launch.c src/psxcore_transfer.c
    src/rocket_cover_cache.c src/target.c)
set_property(SOURCE ${LUNA_SIZE_SOURCES}
    src/ui/file_operations.c src/ui/text_file.c src/ui/view_state.c
    src/ui/appearance.c src/ui/game_options.c
    APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Release>:-Os>")

# Include directories
target_include_directories(${EE_BIN}
    PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

# Custom linker script
separate_arguments(LINKER_FLAGS UNIX_COMMAND ${CMAKE_EXE_LINKER_FLAGS})
list(REMOVE_ITEM LINKER_FLAGS "-T$ENV{PS2SDK}/ee/startup/linkfile")
list(JOIN LINKER_FLAGS " " CMAKE_EXE_LINKER_FLAGS)
target_link_options(${EE_BIN}
    PRIVATE
    -T${CMAKE_CURRENT_SOURCE_DIR}/linkfile
)
set_property(TARGET ${EE_BIN} APPEND PROPERTY LINK_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/linkfile")

# Link libraries
target_link_libraries(${EE_BIN}
    pad
    mc
    poweroff
    patches
    fileXio
    libdebug.a # Fatal startup error display; required on retail hardware.
    gskit_toolkit
    gskit
    dmakit
    png
    z
    m
    tiff
    ps2snd
)

# Set link flags for PS2
set_target_properties(${EE_BIN} PROPERTIES
    LINK_FLAGS "-s"
)

# Create packed binary
set(PS2_PACKER "${PS2DEV}/bin/ps2-packer" CACHE FILEPATH "PS2 ELF packer executable")
add_custom_command(
    TARGET ${EE_BIN}
    POST_BUILD
    COMMAND "${PS2_PACKER}"
            ${EE_BIN}
            ${EE_BIN_PKD}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    COMMENT "Packing ${EE_BIN} as ${EE_BIN_PKD}"
)
