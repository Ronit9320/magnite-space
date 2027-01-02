cmake_minimum_required(VERSION 3.20)
# Read the same identity used by the backend and release scripts.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/backend/_version.py"
    MAGNITE_VERSION_LINE REGEX "^RELEASE_VERSION = ")
string(REGEX MATCH "v[0-9]+\\.[0-9]+(\\.[0-9]+)?-preview(\\.[0-9]+)?" MAGNITE_VERSION "${MAGNITE_VERSION_LINE}")
if(NOT MAGNITE_VERSION)
    message(FATAL_ERROR "Invalid canonical release identity")
endif()
string(REGEX MATCH "[0-9]+\\.[0-9]+(\\.[0-9]+)?" MAGNITE_NUMERIC_VERSION "${MAGNITE_VERSION}")
if(MAGNITE_NUMERIC_VERSION MATCHES "^[0-9]+\\.[0-9]+$")
    string(APPEND MAGNITE_NUMERIC_VERSION ".0")
endif()
project(magnite-app VERSION ${MAGNITE_NUMERIC_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    add_compile_options(-Wall -Wextra)
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Svg)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Qt6 QUIET COMPONENTS DBus)
endif()

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/backend/_version.py" MAGNITE_SEQUENCE_LINE REGEX "^UPDATE_SEQUENCE = ")
string(REGEX MATCH "[0-9]+" MAGNITE_UPDATE_SEQUENCE "${MAGNITE_SEQUENCE_LINE}")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/backend/_version.py" MAGNITE_SCHEMA_LINE REGEX "^DATA_SCHEMA = ")
string(REGEX MATCH "[0-9]+" MAGNITE_DATA_SCHEMA "${MAGNITE_SCHEMA_LINE}")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/backend/_version.py" MAGNITE_REPOSITORY_LINE REGEX "^RELEASE_REPOSITORY = ")
# Not a cache entry: an old build folder would keep the previous name.
string(REGEX REPLACE "^RELEASE_REPOSITORY = \"([^\"]*)\".*$" "\\1" MAGNITE_RELEASE_REPOSITORY "${MAGNITE_REPOSITORY_LINE}")
if(NOT MAGNITE_RELEASE_REPOSITORY MATCHES "^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$")
    message(FATAL_ERROR "Invalid GitHub release repository")
endif()
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/../packaging/keys/update-public.pem" MAGNITE_UPDATE_PUBLIC_KEY)
# Build-time feature profile shared with the backend and packaging.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/backend/_features.py" MAGNITE_TOOLS_LINE
     REGEX "^BLUEPRINTS_AND_TOOLS = (True|False)$")
if(NOT MAGNITE_TOOLS_LINE)
    message(FATAL_ERROR "backend/src/backend/_features.py must set BLUEPRINTS_AND_TOOLS = True or False")
endif()
if(MAGNITE_TOOLS_LINE MATCHES "True$")
    set(MAGNITE_BLUEPRINTS_AND_TOOLS 1)
else()
    set(MAGNITE_BLUEPRINTS_AND_TOOLS 0)
endif()
message(STATUS "Blueprints and Tool mode: ${MAGNITE_BLUEPRINTS_AND_TOOLS}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/backend/_version.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/../backend/src/backend/_features.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/../packaging/keys/update-public.pem")
configure_file(src/update_config.h.in generated/update_config.h @ONLY)
configure_file(src/build_features.h.in generated/build_features.h @ONLY)

set(MAGNITE_SOURCES
    # Application core: startup, window, backend process and client, theme, updates
    src/attachments.cpp
    src/attachments.h
    src/backend_client.cpp
    src/appstate.cpp
    src/appstate.h
    src/searchindex.cpp
    src/searchindex.h
    src/searchitems.cpp
    src/searchitems.h
    src/panelhistory.h
    src/backend_manager.cpp
    src/dataset_downloads.cpp
    src/dataset_downloads.h
    src/download_manager.cpp
    src/hub_credentials.cpp
    src/download_manager.h
    src/main.cpp
    src/mainwindow.cpp
    src/mainwindow_selftest.cpp
    src/mainwindow_film.cpp
    src/reasoning.h
    src/codecolors.h
    src/systemappearance.cpp
    src/theme.cpp
    src/trainingduration.h
    src/modelfacts.h
    src/modellabels.h
    src/linkedlabel.h
    src/trainingformat.h
    src/update_manager.cpp
    src/update_manager.h

    # Blueprints workspace
    src/panels/blueprintautomation.cpp
    src/panels/blueprintbackend.cpp
    src/panels/blueprintbindingfields.cpp
    src/panels/blueprintbindingfields.h
    src/panels/blueprintconnections.cpp
    src/panels/blueprintdetails.cpp
    src/panels/blueprintdetails.h
    src/panels/blueprintinspector.cpp
    src/panels/blueprintinspector.h
    src/panels/blueprintexplorer.cpp
    src/panels/blueprintexplorer.h
    src/panels/blueprintlauncher.cpp
    src/panels/blueprintlauncher.h
    src/panels/blueprintnewproject.cpp
    src/panels/blueprintnewproject.h
    src/panels/blueprintlibrarydock.cpp
    src/panels/blueprintlibrarydock.h
    src/panels/blueprintnodedialog.cpp
    src/panels/blueprintnodedialog.h
    src/panels/blueprintnodefields.cpp
    src/panels/blueprintnodefields.h
    src/panels/blueprintpanel.cpp
    src/panels/blueprintpanel.h
    src/panels/blueprintactivity.cpp
    src/panels/blueprintactivity.h
    src/panels/blueprintpreview.cpp
    src/panels/blueprintpreview.h
    src/panels/blueprintquickadd.cpp
    src/panels/blueprintquickadd.h
    src/panels/blueprintruns.cpp
    src/panels/blueprinttopbar.cpp
    src/panels/blueprinttopbar.h
    src/panels/blueprintui.cpp
    src/panels/blueprintui.h
    src/panels/conversationrunpanel.cpp
    src/panels/workflowinputs.cpp
    src/panels/workflowinputs.h
    src/widgets/blueprintitems.cpp
    src/widgets/blueprintitems.h
    src/widgets/blueprintminimap.cpp
    src/widgets/blueprintminimap.h
    src/widgets/blueprintscene.cpp
    src/widgets/blueprintscene.h
    src/widgets/blueprintstyle.cpp
    src/widgets/blueprintstyle.h
    src/widgets/blueprintview.cpp
    src/widgets/blueprintview.h
    src/widgets/busydots.cpp
    src/widgets/appstatusbar.cpp
    src/widgets/appstatusbar.h
    src/widgets/busydots.h
    src/widgets/modelchip.cpp
    src/widgets/modelchip.h
    src/widgets/searchfield.cpp
    src/widgets/searchfield.h
    src/widgets/livereply.cpp
    src/widgets/livereply.h
    src/widgets/workflowtabs.cpp
    src/widgets/workflowtabs.h
    src/widgets/panelresizer.cpp
    src/widgets/panelresizer.h
    src/widgets/popupstyle.cpp
    src/widgets/popupstyle.h
    src/widgets/replyview.cpp
    src/widgets/replyview.h
    src/panels/archivedchats.cpp
    src/panels/archivedchats.h
    src/widgets/searchpalette.cpp
    src/widgets/searchpalette.h

    # Workspaces and their parts
    src/panels/basepanel.cpp
    src/panels/chatbubble.cpp
    src/panels/chathistorycontroller.cpp
    src/panels/chathistorycontroller.h
    src/panels/chatpanel.cpp
    src/panels/chatstore.cpp
    src/panels/chatstore.h
    src/panels/chattree.cpp
    src/panels/chattree.h
    src/panels/docslibrary.cpp
    src/panels/docslibrary.h
    src/panels/docspanel.cpp
    src/panels/docspanel.h
    src/panels/datasethubview.cpp
    src/panels/datasethubview.h
    src/panels/datasetimportdialog.cpp
    src/panels/datasetimportdialog.h
    src/panels/devicefilesview.cpp
    src/panels/devicefilesview.h
    src/panels/hubui.h
    src/panels/adapterdialogs.cpp
    src/panels/adapterdialogs.h
    src/panels/adapterstab.cpp
    src/panels/adapterstab.h
    src/panels/downloadspanel.cpp
    src/panels/downloadspanel.h
    src/panels/greeting.cpp
    src/panels/greeting.h
    src/panels/homepanel.cpp
    src/panels/homepanel.h
    src/panels/activityentry.h
    src/panels/librarypanel.cpp
    src/panels/messagerow.cpp
    src/panels/messagerow.h
    src/panels/modelcard.cpp
    src/panels/modelhubpanel.cpp
    src/panels/hubfilterdialog.cpp
    src/panels/hubfilterdialog.h
    src/panels/hubdetailpage.cpp
    src/panels/hubdetailpage.h
    src/panels/modelhubpanel.h
    src/panels/modelsworkspace.cpp
    src/panels/modelsworkspace.h
    src/panels/modelspanel.cpp
    src/panels/ragdoccard.cpp
    src/panels/ragpanel.cpp
    src/panels/ragparams.cpp
    src/panels/ragparams.h
    src/panels/settingspanel.cpp
    src/panels/graphicscard.cpp
    src/panels/trainingpanel.cpp
    src/panels/newrundialog.cpp
    src/panels/newrundialog.h

    # Shared widgets
    src/widgets/attachmenttray.cpp
    src/widgets/attachmenttray.h
    src/widgets/brandmark.cpp
    src/widgets/brandmark.h
    src/widgets/button.cpp
    src/widgets/button.h
    src/widgets/chathistorylist.cpp
    src/widgets/chathistorylist.h
    src/widgets/clickfeedback.cpp
    src/widgets/clickfeedback.h
    src/widgets/clicksurface.h
    src/widgets/listrow.h
    src/widgets/modelpicker.cpp
    src/widgets/modelpicker.h
    src/widgets/combobox.cpp
    src/widgets/combobox.h
    src/widgets/componentfocus.cpp
    src/widgets/componentfocus.h
    src/widgets/confirmation.h
    src/widgets/contextmeter.cpp
    src/widgets/contextmeter.h
    src/widgets/docscontentview.cpp
    src/widgets/docscontentview.h
    src/widgets/edgescrollbar.cpp
    src/widgets/edgescrollbar.h
    src/widgets/floatingpanel.cpp
    src/widgets/floatingpanel.h
    src/widgets/flowlayout.cpp
    src/widgets/holdpaint.h
    src/widgets/librarydialog.h
    src/widgets/logoanimation.cpp
    src/widgets/logoanimation.h
    src/widgets/motion.h
    src/widgets/namedialog.cpp
    src/widgets/namedialog.h
    src/widgets/overviewtile.cpp
    src/widgets/overviewtile.h
    src/widgets/profilemenu.cpp
    src/widgets/profilemenu.h
    src/widgets/progressbar.cpp
    src/widgets/progressbar.h
    src/widgets/runtimesetup.cpp
    src/widgets/runtimesetup.h
    src/widgets/settingssummary.cpp
    src/widgets/settingssummary.h
    src/widgets/settingswindow.cpp
    src/widgets/settingswindow.h
    src/widgets/shortcuts.h
    src/widgets/sidebar.cpp
    src/widgets/sidebar.h
    src/widgets/sidebarstate.cpp
    src/widgets/sidebarstate.h
    src/widgets/smoothscrollbar.cpp
    src/widgets/smoothscrollbar.h
    src/widgets/smoothwheel.cpp
    src/widgets/spinbox.h
    src/widgets/studiocanvas.cpp
    src/widgets/studiocanvas.h
    src/widgets/surface.h
    src/widgets/systemdialog.cpp
    src/widgets/systemdialog.h
    src/widgets/tabwidget.cpp
    src/widgets/uikit.cpp
    src/widgets/uikit.h
    src/widgets/tabwidget.h
    src/widgets/themechoice.cpp
    src/widgets/themechoice.h
    src/widgets/toggleswitch.cpp
    src/widgets/toggleswitch.h
    src/widgets/trainingchart.cpp
    src/widgets/trainingchart.h
    src/widgets/utilizationmeter.cpp
    src/widgets/utilizationmeter.h
    src/widgets/versionswitcher.cpp
    src/widgets/versionswitcher.h
    src/widgets/plaintextlabels.cpp
    src/widgets/plaintextlabels.h
    src/widgets/wheelguard.cpp
    src/widgets/wheelguard.h
    src/widgets/windowchrome.cpp
    src/widgets/windowchrome.h

    # Built-in verification (--ui-check, --selftest, ...; see src/testing/AGENTS.md)
    src/testing/attachment_tests.cpp
    src/testing/chatui_tests.cpp
    src/testing/chatui_tests.h
    src/testing/attachment_tests.h
    src/testing/blueprint_editor_tests.cpp
    src/testing/blueprint_editor_tests.h
    src/testing/blueprint_test_support.h
    src/testing/blueprint_tests.cpp
    src/testing/blueprint_tests.h
    src/testing/docs_tests.cpp
    src/testing/docs_tests.h
    src/testing/dragevent.h
    src/testing/dialogchrome.h
    src/testing/frameaudit.h
    src/testing/modelhub_tests.cpp
    src/testing/modelhub_tests.h
    src/testing/behaviour_tests.cpp
    src/testing/behaviour_tests.h
    src/testing/ragparams_tests.cpp
    src/testing/ragparams_tests.h
    src/testing/reasoning_tests.cpp
    src/testing/reasoning_tests.h
    src/testing/restart_tests.cpp
    src/testing/restart_tests.h
    src/testing/settings_tests.cpp
    src/testing/settings_tests.h
    src/testing/textfit.h
    src/testing/toolmode_tests.cpp
    src/testing/toolmode_tests.h
    src/testing/uicheck.cpp
    src/testing/uicheck.h
    src/testing/windowchrome_tests.cpp
    src/testing/windowchrome_tests.h

    # Embedded resources
    resources.qrc
)

add_executable(magnite-app ${MAGNITE_SOURCES})

unset(MAGNITE_BUILD_LABEL CACHE) # Discard labels left by older packaging builds.
set(MAGNITE_BUILD_LABEL "${MAGNITE_VERSION}")
target_compile_definitions(magnite-app PRIVATE MAGNITE_BUILD_LABEL="${MAGNITE_BUILD_LABEL}")
if(WIN32)
    enable_language(RC)
    foreach(field PROJECT_VERSION_MAJOR PROJECT_VERSION_MINOR PROJECT_VERSION_PATCH MAGNITE_UPDATE_SEQUENCE)
        if(${field} GREATER 65535)
            message(FATAL_ERROR "${field} exceeds Windows version resource field")
        endif()
    endforeach()
    configure_file(src/windows.rc.in generated/windows.rc @ONLY)
    target_sources(magnite-app PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated/windows.rc")
    set_target_properties(magnite-app PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

# macOS packaging only: produce Magnite.app. Off by default so the documented
# ./build/magnite-app dev/CI workflow is unchanged. See docs/release/macos/adr/0007.
option(MAGNITE_MACOS_BUNDLE "Build a Magnite.app bundle (macOS packaging only)" OFF)
if(APPLE AND MAGNITE_MACOS_BUNDLE)
    set(MAGNITE_MACOS_MIN_VERSION "14.0" CACHE STRING "LSMinimumSystemVersion written to Info.plist")
    set(MAGNITE_MACOS_ICON "${CMAKE_CURRENT_SOURCE_DIR}/../build/packaging/macos/magnite.icns"
        CACHE FILEPATH "Bundle icon; create it with packaging/macos/make_icon.sh")
    if(NOT EXISTS "${MAGNITE_MACOS_ICON}")
        message(FATAL_ERROR "Missing ${MAGNITE_MACOS_ICON}: run packaging/macos/make_icon.sh first")
    endif()
    get_filename_component(MAGNITE_MACOS_ICON_NAME "${MAGNITE_MACOS_ICON}" NAME)
    set_source_files_properties("${MAGNITE_MACOS_ICON}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(magnite-app PRIVATE "${MAGNITE_MACOS_ICON}")
    set_target_properties(magnite-app PROPERTIES
        OUTPUT_NAME Magnite   # bundle directory and executable become Magnite.app / Magnite
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/../packaging/macos/Info.plist.in"
        MACOSX_BUNDLE_BUNDLE_NAME "Magnite Space"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.magnite.magnite-llm"
        MACOSX_BUNDLE_ICON_FILE "${MAGNITE_MACOS_ICON_NAME}"
        # CFBundleShortVersionString must be numeric; the full label goes in MagniteBuildLabel.
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.${PROJECT_VERSION_PATCH}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${MAGNITE_UPDATE_SEQUENCE}"
        # The installed bundle loads Qt from Contents/Frameworks (filled by macdeployqt,
        # which only rewrites existing rpaths and adds none of its own).
        INSTALL_RPATH "@executable_path/../Frameworks")
    install(TARGETS magnite-app BUNDLE DESTINATION .)
else()
    install(TARGETS magnite-app RUNTIME DESTINATION bin)
endif()

target_include_directories(magnite-app PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")

target_link_libraries(magnite-app PRIVATE
    Qt6::Widgets
    Qt6::Network
    Qt6::Svg
    OpenSSL::Crypto
)

# The Hugging Face token lives in the system password store (hub_credentials.cpp).
# Linux loads libsecret at run time, so it is neither a build nor a start-up dependency.
if(APPLE)
    target_link_libraries(magnite-app PRIVATE "-framework Security" "-framework CoreFoundation")
elseif(WIN32)
    target_link_libraries(magnite-app PRIVATE advapi32)
else()
    target_link_libraries(magnite-app PRIVATE ${CMAKE_DL_LIBS})
endif()

if(TARGET Qt6::DBus)
    target_link_libraries(magnite-app PRIVATE Qt6::DBus)
    target_compile_definitions(magnite-app PRIVATE MAGNITE_DESKTOP_DBUS)
endif()

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(magnite-update-helper ../packaging/update_helper.cpp)
    set_target_properties(magnite-update-helper PROPERTIES AUTOMOC OFF AUTORCC OFF AUTOUIC OFF)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_link_options(magnite-update-helper PRIVATE -static-libstdc++ -static-libgcc)
    endif()
    install(TARGETS magnite-update-helper RUNTIME DESTINATION bin)
endif()

include(CTest)
if(BUILD_TESTING)
    add_executable(magnite-update-tests src/testing/update_tests.cpp src/update_manager.cpp src/update_manager.h)
    target_include_directories(magnite-update-tests PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(magnite-update-tests PRIVATE Qt6::Network OpenSSL::Crypto)
    add_test(NAME update-manifest COMMAND magnite-update-tests)
endif()
