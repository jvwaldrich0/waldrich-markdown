# SPDX-License-Identifier: GPL-3.0-or-later
cmake_minimum_required(VERSION 3.24)
project(waldrich-markdown VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(APP_ID lu.waldrich.Markdown)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

find_package(Qt6 6.9 REQUIRED COMPONENTS Quick Svg DBus Network Widgets LinguistTools)
find_package(Qt6 OPTIONAL_COMPONENTS Test)
find_package(KF6Runner QUIET) # only for a test
find_package(KF6Config REQUIRED)
find_package(KF6WindowSystem REQUIRED)
find_package(KF6SyntaxHighlighting REQUIRED)
find_package(md4c CONFIG REQUIRED) # 0.6 or later, for the footnotes
include(GNUInstallDirs)
qt_standard_project_setup(REQUIRES 6.9 I18N_TRANSLATED_LANGUAGES pt es)

file(GLOB QML_FILES RELATIVE ${CMAKE_SOURCE_DIR} CONFIGURE_DEPENDS qml/*.qml)
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
set(CORE src/book.h src/book.cpp src/files.h src/files.cpp src/decoder.h src/decoder.cpp src/pool.h src/pool.cpp src/images.h src/images.cpp
    src/colors.h src/colors.cpp src/reader.h src/reader.cpp src/mark.h src/mark.cpp src/page.h src/page.cpp src/access.h src/access.cpp)
set(LIBS Qt6::Quick Qt6::Svg Qt6::DBus Qt6::Network KF6::ConfigCore KF6::WindowSystem KF6::SyntaxHighlighting md4c::md4c)

qt_add_executable(waldrich-markdown src/main.cpp)
qt_add_qml_module(waldrich-markdown URI WaldrichMarkdown
    SOURCES ${CORE} src/answers.h src/answers.cpp src/recent.h src/recent.cpp src/desktop.h src/desktop.cpp src/frame.h src/frame.cpp
    QML_FILES ${QML_FILES})
target_include_directories(waldrich-markdown PRIVATE src)
target_compile_definitions(waldrich-markdown PRIVATE APP_ID="${APP_ID}" APP_VERSION="${PROJECT_VERSION}")
target_compile_options(waldrich-markdown PRIVATE -Wall -Wextra)
target_link_libraries(waldrich-markdown PRIVATE ${LIBS} Qt6::Widgets)
qt_add_resources(waldrich-markdown "icon" PREFIX "/" BASE data FILES data/icon.svg)
qt_add_translations(TARGETS waldrich-markdown TS_FILES i18n/waldrich-markdown_pt.ts i18n/waldrich-markdown_es.ts RESOURCE_PREFIX /i18n)

if(TARGET Qt6::Test)
    enable_testing()
    qt_add_executable(tst_markdown EXCLUDE_FROM_ALL tests/tst_markdown.cpp ${CORE})
    target_include_directories(tst_markdown PRIVATE src)
    target_compile_options(tst_markdown PRIVATE -Wall -Wextra)
    target_link_libraries(tst_markdown PRIVATE ${LIBS} Qt6::Test)
    add_test(NAME markdown COMMAND tst_markdown)
    set_tests_properties(markdown PROPERTIES TIMEOUT 180 ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
    qt_add_executable(tst_look EXCLUDE_FROM_ALL tests/tst_look.cpp src/desktop.h src/desktop.cpp)
    target_include_directories(tst_look PRIVATE src)
    target_compile_options(tst_look PRIVATE -Wall -Wextra)
    target_link_libraries(tst_look PRIVATE Qt6::Gui Qt6::Qml Qt6::Test KF6::ConfigCore)
    add_test(NAME look COMMAND dbus-run-session -- $<TARGET_FILE:tst_look>) # on a bus of its own, away from the desktop
    if(TARGET KF6::Runner)
        qt_add_executable(tst_answers EXCLUDE_FROM_ALL tests/tst_answers.cpp src/answers.h)
        target_include_directories(tst_answers PRIVATE src)
        target_compile_definitions(tst_answers PRIVATE BUILD_DIR="${CMAKE_BINARY_DIR}" BIN_DIR="${CMAKE_INSTALL_FULL_BINDIR}")
        target_compile_options(tst_answers PRIVATE -Wall -Wextra)
        target_link_libraries(tst_answers PRIVATE Qt6::DBus Qt6::Gui Qt6::Test KF6::Runner)
        add_test(NAME answers COMMAND tst_answers)
    endif()
endif()

configure_file(data/waldrich-markdown.desktop.in ${APP_ID}.desktop @ONLY)
configure_file(data/dbus-search.in ${APP_ID}.Search.service @ONLY)
configure_file(data/krunner.desktop.in krunner/${APP_ID}.desktop @ONLY)
install(TARGETS waldrich-markdown)
install(FILES ${CMAKE_BINARY_DIR}/${APP_ID}.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ${CMAKE_BINARY_DIR}/${APP_ID}.Search.service DESTINATION ${CMAKE_INSTALL_DATADIR}/dbus-1/services)
install(FILES ${CMAKE_BINARY_DIR}/krunner/${APP_ID}.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/krunner/dbusplugins)
install(FILES data/icon.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps RENAME ${APP_ID}.svg)
