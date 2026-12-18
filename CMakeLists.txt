# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# For local development - use EXTRA_COMPONENT_DIRS if folder exists
# For production builds - components are fetched via idf_component.yml
# Override with: cmake -DCIKON_COMPONENTS_PATH=/custom/path ..
if(NOT DEFINED CIKON_COMPONENTS_PATH)
    set(CIKON_COMPONENTS_PATH "../cikon-iot-solution/components")
endif()

if(EXISTS "${CMAKE_CURRENT_LIST_DIR}/${CIKON_COMPONENTS_PATH}")
    set(EXTRA_COMPONENT_DIRS
        "${CIKON_COMPONENTS_PATH}"
        "${CIKON_COMPONENTS_PATH}/cikon_supervisor_adapters"
    )
    message(STATUS "Using local components from: ${EXTRA_COMPONENT_DIRS}")
endif()

if(NOT DEFINED DEVICE_PROFILE)
    if(DEFINED ENV{DEVICE_PROFILE})
        # Cached: when ninja reruns cmake by itself, the preset's environment is gone
        set(DEVICE_PROFILE "$ENV{DEVICE_PROFILE}" CACHE STRING "Device profile")
        message(STATUS "DEVICE_PROFILE from environment: ${DEVICE_PROFILE}")
    else()
        set(DEVICE_PROFILE "cikonesp")
        message(WARNING "DEVICE_PROFILE not set, defaulting to ${DEVICE_PROFILE}")
    endif()
endif()

set(DEVICE_DIR "${CMAKE_CURRENT_LIST_DIR}/devices/${DEVICE_PROFILE}")
if(NOT EXISTS "${DEVICE_DIR}")
    message(FATAL_ERROR "Device profile not found: ${DEVICE_DIR}")
endif()

set(DEVICE_CONFIG_DIR "${DEVICE_DIR}/config")
set(DEVICE_CERTS_DIR  "${DEVICE_DIR}/certs")

message(STATUS "Using device profile: ${DEVICE_PROFILE}")
message(STATUS "DEVICE_CONFIG_DIR: ${DEVICE_CONFIG_DIR}")
message(STATUS "DEVICE_CERTS_DIR: ${DEVICE_CERTS_DIR}")

# Make variables visible to all components
idf_build_set_property(DEVICE_CONFIG_DIR "${DEVICE_CONFIG_DIR}")
idf_build_set_property(DEVICE_CERTS_DIR "${DEVICE_CERTS_DIR}")

# Staging directory for the LittleFS image. Components (e.g. cikon_http) copy
# their own assets here; certs are copied below. The image is created after
# project() so the tree is fully populated first.
set(LITTLEFS_IMAGE_DIR "${CMAKE_BINARY_DIR}/littlefs_image")
idf_build_set_property(LITTLEFS_IMAGE_DIR "${LITTLEFS_IMAGE_DIR}")

# Load sdkconfig.defaults from both root and device profile
# ESP-IDF automatically adds .${IDF_TARGET} variants (e.g., .esp32) after each file
# Order: base -> base.esp32 -> device -> device.esp32
set(SDKCONFIG_DEFAULTS
    "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults"
    "${DEVICE_DIR}/sdkconfig.defaults"
)

# Use device-specific partition table if it exists
if(EXISTS "${DEVICE_DIR}/partition_table.csv")
    set(GENERATED_PT_CONFIG "${CMAKE_BINARY_DIR}/device_partition_table.defaults")
    file(WRITE "${GENERATED_PT_CONFIG}" "CONFIG_PARTITION_TABLE_CUSTOM_FILENAME=\"devices/${DEVICE_PROFILE}/partition_table.csv\"\n")
    list(APPEND SDKCONFIG_DEFAULTS "${GENERATED_PT_CONFIG}")
    message(STATUS "Using device-specific partition table: devices/${DEVICE_PROFILE}/partition_table.csv")
endif()

# The uplink is chosen in the profile's network.yaml (uplink: wifi, ethernet or thread), not in
# sdkconfig.defaults. It has to become the CONFIG_NETWORK_UPLINK_* option before sdkconfig is made,
# so it is read here and handed over as one more defaults file. The network adapter's generator
# checks the word itself later. Written only when it changes, so a configure run stays quiet.
# Two forms: "uplink: wifi", or "uplink:" with "type: wifi" and options under it. The option
# ipv6: true adds the IPv6 options of a device that talks to Thread through a border router
# (address from the router's prefix, routes from its advertisements). It is for the devices on
# the router's WiFi or Ethernet side, not for the border router itself, which sends those
# advertisements and needs no such option. It only adds: false turns nothing off.
set(NETWORK_PROFILE_YAML "${DEVICE_CONFIG_DIR}/cikon_network/network.yaml")
if(EXISTS "${NETWORK_PROFILE_YAML}")
    file(READ "${NETWORK_PROFILE_YAML}" NETWORK_YAML_TEXT)
    set(NETWORK_UPLINK_WORD "")
    set(NETWORK_UPLINK_IPV6 FALSE)
    if(NETWORK_YAML_TEXT MATCHES "(^|\n)uplink:[ \t]*\"?([a-z]+)\"?[ \t]*(#[^\n]*)?(\n|$)")
        set(NETWORK_UPLINK_WORD "${CMAKE_MATCH_2}")
    elseif(NETWORK_YAML_TEXT MATCHES "(^|\n)uplink:[ \t]*(#[^\n]*)?\n(([ \t]+[^\n]*(\n|$))+)")
        set(NETWORK_UPLINK_OPTIONS "${CMAKE_MATCH_3}")
        if(NETWORK_UPLINK_OPTIONS MATCHES "(^|\n)[ \t]+type:[ \t]*\"?([a-z]+)\"?")
            set(NETWORK_UPLINK_WORD "${CMAKE_MATCH_2}")
        endif()
        if(NETWORK_UPLINK_OPTIONS MATCHES "(^|\n)[ \t]+ipv6:[ \t]*true")
            set(NETWORK_UPLINK_IPV6 TRUE)
        endif()
    endif()
    if(NETWORK_UPLINK_WORD)
        string(TOUPPER "${NETWORK_UPLINK_WORD}" NETWORK_UPLINK)
        set(NETWORK_UPLINK_DEFAULTS "CONFIG_NETWORK_UPLINK_${NETWORK_UPLINK}=y\n")
        if(NETWORK_UPLINK_IPV6)
            string(APPEND NETWORK_UPLINK_DEFAULTS
                "CONFIG_LWIP_IPV6_AUTOCONFIG=y\n"
                "CONFIG_LWIP_IPV6_ND6_ROUTE_INFO_OPTION_SUPPORT=y\n")
        endif()
        set(GENERATED_UPLINK_CONFIG "${CMAKE_BINARY_DIR}/network_uplink.defaults")
        file(CONFIGURE OUTPUT "${GENERATED_UPLINK_CONFIG}" CONTENT "${NETWORK_UPLINK_DEFAULTS}" @ONLY)
        list(APPEND SDKCONFIG_DEFAULTS "${GENERATED_UPLINK_CONFIG}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${NETWORK_PROFILE_YAML}")
        message(STATUS "Uplink from network.yaml: ${NETWORK_UPLINK_WORD}, IPv6 options: ${NETWORK_UPLINK_IPV6}")
    endif()
endif()

# Dev overlay — loaded by default, skipped only for release builds
# Usage: BUILD_TYPE=release idf.py build
if(NOT DEFINED BUILD_TYPE)
    if(DEFINED ENV{BUILD_TYPE})
        set(BUILD_TYPE "$ENV{BUILD_TYPE}")
    else()
        set(BUILD_TYPE "dev")
    endif()
endif()

if(NOT BUILD_TYPE STREQUAL "release")
    set(DEV_OVERLAY "${CMAKE_CURRENT_LIST_DIR}/sdkconfig.defaults.dev")
    if(EXISTS "${DEV_OVERLAY}")
        list(APPEND SDKCONFIG_DEFAULTS "${DEV_OVERLAY}")
        message(STATUS "Dev build — loading sdkconfig.defaults.dev")
    endif()
else()
    message(STATUS "Release build — skipping dev overlay")
endif()

message(STATUS "SDKCONFIG_DEFAULTS: ${SDKCONFIG_DEFAULTS}")

# Firmware/bootloader build-time stamps come from __DATE__/__TIME__, which are
# the build host's *local* wall clock with no timezone info attached. Capture
# the host's offset from UTC once at configure time so platform_services.c can
# correct those stamps to real UTC instead of just relabeling local time as "Z".
# (Can't derive this by diffing "UTC epoch" vs "local epoch" via
# string(TIMESTAMP ... "%s") - epoch seconds are timezone-independent by
# definition, so both come out identical. `date +%z` gives the offset directly.)
execute_process(COMMAND date +%z OUTPUT_VARIABLE CIKON_BUILD_TZ_OFFSET_STR OUTPUT_STRIP_TRAILING_WHITESPACE)
string(SUBSTRING "${CIKON_BUILD_TZ_OFFSET_STR}" 0 1 CIKON_BUILD_TZ_SIGN)
string(SUBSTRING "${CIKON_BUILD_TZ_OFFSET_STR}" 1 2 CIKON_BUILD_TZ_HH)
string(SUBSTRING "${CIKON_BUILD_TZ_OFFSET_STR}" 3 2 CIKON_BUILD_TZ_MM)
math(EXPR CIKON_BUILD_TZ_OFFSET_S "${CIKON_BUILD_TZ_HH} * 3600 + ${CIKON_BUILD_TZ_MM} * 60")
if(CIKON_BUILD_TZ_SIGN STREQUAL "-")
    math(EXPR CIKON_BUILD_TZ_OFFSET_S "0 - ${CIKON_BUILD_TZ_OFFSET_S}")
endif()
idf_build_set_property(COMPILE_DEFINITIONS "CIKON_BUILD_TZ_OFFSET_S=${CIKON_BUILD_TZ_OFFSET_S}" APPEND)
message(STATUS "Build host TZ offset vs UTC: ${CIKON_BUILD_TZ_OFFSET_S}s")

idf_build_set_property(MINIMAL_BUILD ON)

project(idfnode)

# ---------------------------------------------------------------------------
# LittleFS image: copy the device's certs onto the partition and flash it
# together with the firmware, so nothing has to be uploaded by hand.
# Component-level assets (e.g. web pages) are staged by the owning component
# into LITTLEFS_IMAGE_DIR.
# ---------------------------------------------------------------------------
if(EXISTS "${DEVICE_CERTS_DIR}")
    file(GLOB CERT_FILES "${DEVICE_CERTS_DIR}/*")
    file(COPY ${CERT_FILES} DESTINATION "${LITTLEFS_IMAGE_DIR}/certs")
    message(STATUS "LittleFS image: bundling certs from ${DEVICE_CERTS_DIR}")
endif()

if(EXISTS "${LITTLEFS_IMAGE_DIR}")
    # FLASH_IN_PROJECT: written by `idf.py flash` alongside the firmware.
    littlefs_create_partition_image(littlefs "${LITTLEFS_IMAGE_DIR}" FLASH_IN_PROJECT)
    message(STATUS "LittleFS image from: ${LITTLEFS_IMAGE_DIR}")
endif()
