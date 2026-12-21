cmake_minimum_required(VERSION 3.24)
if(CMAKE_HOST_SYSTEM_NAME STREQUAL "Darwin" AND NOT CMAKE_OSX_DEPLOYMENT_TARGET)
    set(CMAKE_OSX_DEPLOYMENT_TARGET "14.4" CACHE STRING "Minimum supported macOS version" FORCE)
endif()
project(Viamiora LANGUAGES CXX)

string(TIMESTAMP VIAMIORA_YEAR "%Y" UTC)
string(TIMESTAMP VIAMIORA_MONTH "%m" UTC)
string(TIMESTAMP VIAMIORA_DAY "%d" UTC)
string(REGEX REPLACE "^0" "" VIAMIORA_MONTH "${VIAMIORA_MONTH}")
string(REGEX REPLACE "^0" "" VIAMIORA_DAY "${VIAMIORA_DAY}")
set(VIAMIORA_VERSION "${VIAMIORA_YEAR}.${VIAMIORA_MONTH}.${VIAMIORA_DAY}" CACHE STRING "Viamiora display version")
if(NOT VIAMIORA_VERSION MATCHES "^(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)(-SNAPSHOT)?$")
    message(FATAL_ERROR "VIAMIORA_VERSION must be a UTC date SemVer or its -SNAPSHOT form")
endif()
string(REGEX MATCH "^([0-9]+)\\.([0-9]+)\\.([0-9]+)" VIAMIORA_DATE "${VIAMIORA_VERSION}")
math(EXPR VIAMIORA_YEAR_NUMBER "${CMAKE_MATCH_1}")
math(EXPR VIAMIORA_MONTH_NUMBER "${CMAKE_MATCH_2}")
math(EXPR VIAMIORA_DAY_NUMBER "${CMAKE_MATCH_3}")
if(VIAMIORA_YEAR_NUMBER LESS 1 OR VIAMIORA_MONTH_NUMBER LESS 1 OR VIAMIORA_MONTH_NUMBER GREATER 12 OR
   VIAMIORA_DAY_NUMBER LESS 1 OR VIAMIORA_DAY_NUMBER GREATER 31)
    message(FATAL_ERROR "VIAMIORA_VERSION must contain a valid UTC calendar month and day")
endif()
string(REGEX REPLACE "-SNAPSHOT$" "" VIAMIORA_BUILD_VERSION "${VIAMIORA_VERSION}")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
option(VIAMIORA_NATIVE_ADAPTER_TESTS "Build only native platform integrations and their tests" OFF)
include(CTest)
if(VIAMIORA_NATIVE_ADAPTER_TESTS)
    if(NOT BUILD_TESTING)
        message(FATAL_ERROR "VIAMIORA_NATIVE_ADAPTER_TESTS requires BUILD_TESTING")
    endif()
    find_package(Qt6 6.4 REQUIRED COMPONENTS Core Test)
    include(cmake/CredentialStore.cmake)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        find_package(Qt6 6.4 REQUIRED COMPONENTS Concurrent Qml)
        pkg_check_modules(EBOOK REQUIRED IMPORTED_TARGET libebook-1.2)
        add_library(viamiora-system-contacts STATIC src/SystemContacts.hpp src/SystemContacts_linux.cpp)
        set_target_properties(viamiora-system-contacts PROPERTIES AUTOMOC ON)
        target_include_directories(viamiora-system-contacts PUBLIC src)
        target_link_libraries(viamiora-system-contacts PUBLIC Qt6::Qml PRIVATE Qt6::Concurrent PkgConfig::EBOOK)
        add_executable(system-contacts-test tests/SystemContactsLinuxTest.cpp)
        set_target_properties(system-contacts-test PROPERTIES AUTOMOC ON)
        target_link_libraries(system-contacts-test PRIVATE viamiora-system-contacts Qt6::Test PkgConfig::EBOOK)
        add_test(NAME system-contacts COMMAND system-contacts-test)
    endif()
    return()
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
    message(FATAL_ERROR "The iOS/iPadOS app needs native calendar, contacts, credential, and media integration before it can be built. See docs/spec/platform-delivery.md.")
endif()
if(NOT CMAKE_SYSTEM_NAME STREQUAL "Darwin")
    message(FATAL_ERROR "Viamiora currently builds only on macOS. Native adapters and installed-package checks are required for other platforms. See docs/spec/platform-delivery.md.")
endif()
enable_language(OBJCXX)

find_package(Qt6 6.11 REQUIRED COMPONENTS Quick QuickControls2 Network WebView Concurrent LinguistTools)
if(BUILD_TESTING)
    find_package(Qt6 6.11 REQUIRED COMPONENTS Test)
endif()
if(APPLE)
    set(VIAMIORA_QT_MACOS_MINIMUM "14.4")
    string(TOUPPER "${CMAKE_BUILD_TYPE}" qt_build_config)
    foreach(component Core Gui Qml Quick QuickControls2 Network WebView Concurrent)
        get_target_property(qt_binary Qt6::${component} IMPORTED_LOCATION)
        # A standalone Qt module build can export only configuration-specific paths.
        if(NOT qt_binary AND qt_build_config)
            get_target_property(qt_binary Qt6::${component} IMPORTED_LOCATION_${qt_build_config})
        endif()
        if(NOT qt_binary)
            get_target_property(qt_available_configs Qt6::${component} IMPORTED_CONFIGURATIONS)
            foreach(qt_config IN LISTS qt_available_configs)
                get_target_property(qt_binary Qt6::${component} IMPORTED_LOCATION_${qt_config})
                if(qt_binary)
                    break()
                endif()
            endforeach()
        endif()
        if(NOT qt_binary)
            message(FATAL_ERROR "Cannot inspect Qt ${component} deployment target")
        endif()
        if(qt_binary MATCHES "^(/opt/homebrew|/usr/local)/")
            set(VIAMIORA_PACKAGE_MANAGER_QT TRUE)
        endif()
        execute_process(COMMAND /usr/bin/otool -l "${qt_binary}"
            OUTPUT_VARIABLE qt_load_commands RESULT_VARIABLE inspection_result)
        if(NOT inspection_result EQUAL 0)
            message(FATAL_ERROR "Cannot inspect Qt ${component} deployment target")
        endif()
        string(REGEX MATCHALL "minos[ \t]+[0-9]+(\\.[0-9]+)+" qt_minimums "${qt_load_commands}")
        if(NOT qt_minimums)
            message(FATAL_ERROR "Qt ${component} has no readable macOS deployment target")
        endif()
        foreach(qt_minimum IN LISTS qt_minimums)
            string(REGEX REPLACE "minos[ \t]+" "" qt_minimum "${qt_minimum}")
            if(qt_minimum VERSION_GREATER VIAMIORA_QT_MACOS_MINIMUM)
                set(VIAMIORA_QT_MACOS_MINIMUM "${qt_minimum}")
            endif()
        endforeach()
    endforeach()
    # Homebrew may link transitive libraries that require the host's macOS patch level.
    if(VIAMIORA_PACKAGE_MANAGER_QT AND CMAKE_HOST_SYSTEM_VERSION VERSION_GREATER VIAMIORA_QT_MACOS_MINIMUM)
        set(VIAMIORA_QT_MACOS_MINIMUM "${CMAKE_HOST_SYSTEM_VERSION}")
    endif()
    if(VIAMIORA_QT_MACOS_MINIMUM VERSION_GREATER CMAKE_OSX_DEPLOYMENT_TARGET)
        message(STATUS "Raising macOS deployment target to ${VIAMIORA_QT_MACOS_MINIMUM} for the selected dependencies")
        set(CMAKE_OSX_DEPLOYMENT_TARGET "${VIAMIORA_QT_MACOS_MINIMUM}" CACHE STRING "Minimum supported macOS version" FORCE)
    endif()
endif()
qt_standard_project_setup(REQUIRES 6.11)
include(cmake/CredentialStore.cmake)

add_executable(viamiora MACOSX_BUNDLE
    src/main.cpp
    src/ContactStore.cpp
    src/ContactStore.hpp
    src/ClipboardService.hpp
    src/BrandingService.cpp
    src/BrandingService.hpp
    src/AppearanceService.cpp
    src/AppearanceService.hpp
    src/MeetingStatus.hpp
    src/CalendarService.hpp
    src/SystemContacts.hpp
    src/PortalConfig.cpp
    src/PortalConfig.hpp
    src/PortalSession.cpp
    src/PortalSessionMeetings.cpp
    src/PortalSessionDetails.cpp
    src/PortalSessionBooking.cpp
    src/PortalSession.hpp
    src/MeetingBooking.cpp
    src/MeetingBooking.hpp
    src/MeetingInvitation.cpp
    src/MeetingInvitation.hpp
)
target_sources(viamiora PRIVATE assets/app-icon.icns LICENSE)
set_source_files_properties(assets/app-icon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(LICENSE PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_target_properties(viamiora PROPERTIES MACOSX_BUNDLE_ICON_FILE app-icon.icns)
target_sources(viamiora PRIVATE src/CalendarService_mac.mm src/SystemContacts_mac.mm src/MeetingStatus_mac.mm)
if(SPARKLE_ROOT)
    target_sources(viamiora PRIVATE src/Updates_mac.mm)
    set_source_files_properties(src/Updates_mac.mm PROPERTIES COMPILE_OPTIONS "-fobjc-arc;-F${SPARKLE_ROOT}")
    target_compile_definitions(viamiora PRIVATE VIAMIORA_SPARKLE)
endif()
set_source_files_properties(src/CalendarService_mac.mm src/SystemContacts_mac.mm src/MeetingStatus_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
target_link_libraries(viamiora PRIVATE viamiora-credential-store "-framework AppKit" "-framework EventKit" "-framework Contacts" "-framework Foundation")
set_target_properties(viamiora PROPERTIES MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/src/Info.plist.in")

set_source_files_properties(qml/Main.qml PROPERTIES QT_RESOURCE_ALIAS Main.qml)
set_source_files_properties(qml/MeetingOverview.js PROPERTIES QT_RESOURCE_ALIAS MeetingOverview.js)
qt_add_qml_module(viamiora URI Viamiora VERSION 1.0 QML_FILES qml/Main.qml qml/MeetingOverview.js RESOURCES assets/login-hall.jpg assets/app-icon.png)
set_property(TARGET viamiora PROPERTY QT_EXCLUDE_SOURCES_FROM_TRANSLATION LICENSE)
target_include_directories(viamiora PRIVATE src)
target_link_libraries(viamiora PRIVATE Qt6::Quick Qt6::QuickControls2 Qt6::Network Qt6::WebView Qt6::Concurrent)
target_compile_definitions(viamiora PRIVATE VIAMIORA_VERSION="${VIAMIORA_VERSION}" VIAMIORA_QT_VERSION="${Qt6_VERSION}")
target_compile_options(viamiora PRIVATE $<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-Wall;-Wextra;-Wpedantic>)

if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.env.local")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/.env.local")
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/.env.local" VIAMIORA_SIGN_LINE REGEX "^VIAMIORA_SIGN_IDENTITY=")
    if(VIAMIORA_SIGN_LINE)
        string(REGEX REPLACE "^VIAMIORA_SIGN_IDENTITY=" "" VIAMIORA_SIGN_IDENTITY "${VIAMIORA_SIGN_LINE}")
        set(VIAMIORA_SIGN_IDENTITY_FILE "${CMAKE_CURRENT_BINARY_DIR}/signing-identity.txt")
        file(GENERATE OUTPUT "${VIAMIORA_SIGN_IDENTITY_FILE}" CONTENT "${VIAMIORA_SIGN_IDENTITY}\n")
        set(VIAMIORA_SIGNATURE_STAMP "${CMAKE_CURRENT_BINARY_DIR}/viamiora-signed.stamp")
        add_custom_command(OUTPUT "${VIAMIORA_SIGNATURE_STAMP}"
            COMMAND /usr/bin/codesign --force --sign "${VIAMIORA_SIGN_IDENTITY}" "$<TARGET_BUNDLE_DIR:viamiora>"
            COMMAND "${CMAKE_COMMAND}" -E touch "${VIAMIORA_SIGNATURE_STAMP}"
            DEPENDS viamiora "${VIAMIORA_SIGN_IDENTITY_FILE}"
                    "${CMAKE_CURRENT_BINARY_DIR}/viamiora.app/Contents/Info.plist"
                    "${CMAKE_CURRENT_BINARY_DIR}/viamiora.app/Contents/Resources/LICENSE"
            VERBATIM)
        add_custom_target(viamiora-signed ALL DEPENDS "${VIAMIORA_SIGNATURE_STAMP}")
    endif()
endif()

if(BUILD_TESTING)
    add_test(NAME qml-lint COMMAND Qt6::qmllint -W 0 -I "${CMAKE_CURRENT_BINARY_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/qml/Main.qml")
    add_executable(meeting-overview-test tests/MeetingOverviewTest.cpp)
    target_link_libraries(meeting-overview-test PRIVATE Qt6::Test Qt6::Qml)
    target_compile_definitions(meeting-overview-test PRIVATE VIAMIORA_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME meeting-overview COMMAND meeting-overview-test)
    add_executable(contact-store-test tests/ContactStoreTest.cpp src/ContactStore.cpp src/ContactStore.hpp)
    target_include_directories(contact-store-test PRIVATE src)
    target_link_libraries(contact-store-test PRIVATE Qt6::Test Qt6::Qml)
    add_test(NAME contacts COMMAND contact-store-test)
    add_executable(portal-config-test tests/PortalConfigTest.cpp src/PortalConfig.cpp src/PortalConfig.hpp)
    target_include_directories(portal-config-test PRIVATE src)
    target_link_libraries(portal-config-test PRIVATE Qt6::Test Qt6::Qml)
    add_test(NAME portal-config COMMAND portal-config-test)
    add_executable(portal-session-test tests/PortalSessionTest.cpp src/PortalSession.cpp src/PortalSessionMeetings.cpp src/PortalSessionDetails.cpp src/PortalSessionBooking.cpp src/PortalSession.hpp src/BrandingService.cpp src/BrandingService.hpp src/MeetingBooking.cpp src/MeetingBooking.hpp src/MeetingInvitation.cpp src/MeetingInvitation.hpp src/PortalConfig.cpp src/PortalConfig.hpp)
    target_include_directories(portal-session-test PRIVATE src)
    target_link_libraries(portal-session-test PRIVATE Qt6::Test Qt6::Gui Qt6::Network Qt6::Concurrent Qt6::Qml)
    target_compile_definitions(portal-session-test PRIVATE
        VIAMIORA_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}"
        VIAMIORA_VERSION="${VIAMIORA_VERSION}")
    target_link_libraries(portal-session-test PRIVATE viamiora-credential-store)
    add_test(NAME portal-session COMMAND portal-session-test)
    add_executable(meeting-status-test tests/MeetingStatusTest.mm src/MeetingStatus_mac.mm src/MeetingStatus.hpp)
    set_source_files_properties(tests/MeetingStatusTest.mm src/MeetingStatus_mac.mm PROPERTIES COMPILE_FLAGS "-fobjc-arc")
    target_include_directories(meeting-status-test PRIVATE src)
    target_link_libraries(meeting-status-test PRIVATE Qt6::Test Qt6::Gui Qt6::Qml "-framework AppKit")
    add_test(NAME meeting-status COMMAND meeting-status-test)
endif()

file(GLOB catalogs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/Viamiora_*.ts")
set(translation_targets viamiora)
if(BUILD_TESTING)
    list(APPEND translation_targets portal-config-test portal-session-test)
endif()
qt_add_translations(TARGETS ${translation_targets} SOURCE_TARGETS viamiora
    TS_FILES ${catalogs} RESOURCE_PREFIX /i18n
    NO_GENERATE_PLURALS_TS_FILE LRELEASE_OPTIONS -fail-on-unfinished)
