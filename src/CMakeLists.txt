find_package(Qt6 REQUIRED COMPONENTS LinguistTools)
qt_add_translation(QSNOTE_QM_FILES translations/qsnote_en_US.ts)
get_target_property(QT_QMAKE_EXECUTABLE Qt6::qmake IMPORTED_LOCATION)
execute_process(COMMAND "${QT_QMAKE_EXECUTABLE}" -query QT_INSTALL_TRANSLATIONS
        OUTPUT_VARIABLE QT_TRANSLATIONS_DIR OUTPUT_STRIP_TRAILING_WHITESPACE)
configure_file(resources/translations.qrc.in translations.qrc @ONLY)
add_library(qsnote_i18n OBJECT
        core/ApplicationLanguage.cpp
        ${QSNOTE_QM_FILES}
        ${CMAKE_CURRENT_BINARY_DIR}/translations.qrc
        ../third_party/qsnote-translations.qrc
)
target_include_directories(qsnote_i18n PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(qsnote_i18n PUBLIC Qt6::Core)

add_executable(qsnote WIN32 MACOSX_BUNDLE
        main.cpp
        core/BookArchive.cpp
        core/LargeTextBuffer.cpp
        ui/EbookReader.cpp
        ui/LiteHtmlWidget.cpp
        ui/LiteHtmlWidget.h
        ui/SearchResultsDock.cpp
        ui/SearchResultsDock.h
        ui/FindReplaceDialog.cpp
        ui/FindReplaceDialog.h
        core/TextSearch.cpp
        core/TextSearch.h
        ui/EditorWorkspace.cpp
        ui/EditorWorkspace.h
        ui/git/GitClient.cpp
        ui/git/GitClient.h
        ui/git/GitDialogs.cpp
        ui/git/GitDialogs.h
        ui/git/GitDiffView.cpp
        ui/git/GitDiffView.h
        ui/git/HistoryFileDelegate.h
        ui/git/GitMenu.cpp
        ui/git/GitMenu.h
        ui/PlainTextEditor.cpp
        ui/PlainTextEditor.h
        ui/LargeTextEditor.cpp
        ui/LargeTextEditor.h
        ui/SourceHighlighter.cpp
        ui/SourceHighlighter.h
        ui/MainWindow.cpp
        ui/MainWindow.h
        $<$<PLATFORM_ID:Darwin>:ui/MacWindow.mm>
        $<$<PLATFORM_ID:Darwin>:ui/MacWindow.h>
        ui/PostPropertiesDialog.cpp
        ui/PostPropertiesDialog.h
        ui/OverlayDialog.cpp
        ui/OverlayDialog.h
        ui/SettingsDialog.cpp
        ui/SettingsDialog.h
        ui/SettingsPages.cpp
        ui/SettingsPages.h
        ui/Theme.cpp
        ui/Theme.h
        ui/SiteNavigationIconPicker.cpp
        ui/SiteNavigationIconPicker.h
        ui/SiteContentSettings.cpp
        ui/SiteContentSettings.h
        ui/SiteConfigDialog.cpp
        ui/SiteConfigDialog.h
        ui/TodoWorkspace.cpp
        ui/TodoWorkspace.h
        ui/SitePreviewDialog.cpp
        ui/SitePreviewDialog.h
        ui/EbookExportDialog.cpp
        ui/EbookExportDialog.h
        ui/MarkdownEditor.cpp
        ui/MarkdownEditor.h
        ui/ArticleCard.cpp
        ui/InplacePreview.cpp
        ui/InplacePreview.h
        ui/MarkdownPreview.cpp
        ui/MarkdownPreview.h
        ui/ReadingView.cpp
        ui/ReadingView.h
        ui/FlowLayout.cpp
        ui/FlowLayout.h
        core/UpdateChecker.cpp
        core/UpdateChecker.h
        core/NotebookStore.cpp
        core/NotebookCategories.cpp
        core/NotebookCategories.h
        core/ChapterOperations.cpp
        core/ChapterOperations.h
        core/SitePreviewServer.cpp
        core/SitePreviewServer.h
        core/TextEncoding.cpp
        core/TextEncoding.h
        core/AtomicFile.cpp
        core/AtomicFile.h
        core/ArticleDom.cpp
        core/ArticleParser.cpp
        core/ArticleParser.h
        core/ArticleRenderer.cpp
        core/CodeSyntaxHighlighter.cpp
        core/CodeSyntaxHighlighter.h
        core/MathRenderer.cpp
        core/MathRenderer.h
        core/EbookExporter.cpp
        core/EbookExporter.h
        core/PyplotRenderer.cpp
        core/PyplotRenderer.h
        core/PlantUmlRenderer.cpp
        core/PlantUmlRenderer.h
        core/GraphvizRenderer.cpp
        core/GraphvizRenderer.h
        core/LayerArchRenderer.cpp
        core/LayerArchRenderer.h
        core/PlotRenderer.cpp
        core/PlotRenderer.h
        core/FunctionPlotRenderer.cpp
        core/FunctionPlotRenderer.h
        core/FlowchartRenderer.cpp
        core/FlowchartRenderer.h
        core/WaveDromRenderer.cpp
        core/WaveDromRenderer.h
        core/MarkmapRenderer.cpp
        core/MarkmapRenderer.h
        core/MermaidFlowRenderer.cpp
        core/MermaidFlowRenderer.h
        core/MermaidSequenceRenderer.cpp
        core/MermaidSequenceRenderer.h
        core/MermaidClassRenderer.cpp
        core/MermaidClassRenderer.h
        core/MermaidGanttRenderer.cpp
        core/MermaidGanttRenderer.h
        core/MermaidPieRenderer.cpp
        core/MermaidPieRenderer.h
        core/MermaidXYChartRenderer.cpp
        core/MermaidXYChartRenderer.h
        core/DiagramRuntime.cpp
        core/DiagramRuntime.h
        core/StaticSite.cpp
        core/SiteDocumentLinks.cpp
        core/SiteDocuments.cpp
        core/SiteDocuments.h
        core/SiteGenerator.cpp
        core/SitePage.h
        core/SiteTemplateRenderer.cpp
        core/SiteTemplateRenderer.h
        core/SiteNavigationIcons.cpp
        core/SiteNavigationIcons.h
        core/SiteThemeRenderer.cpp
        core/SiteThemeRenderer.h
        core/FrontMatter.cpp
        core/FrontMatter.h
        core/SourceOutline.cpp
        core/SourceOutline.h
        core/SourceLanguage.cpp
        core/SourceLanguage.h
        core/SourceTree.cpp
        core/SourceTree.h
        core/SitePublisher.cpp
        core/SitePublisher.h
        core/StaticSite.h
        core/NotebookStore.h
        resources/ui.qrc
        resources/math-fonts.qrc
        resources/source-syntax.qrc
        resources/site.qrc
        ../third_party/vtextedit/demo/data/syntax/syntax.qrc
)

if (WIN32)
    # The editor DLL does not export the cmark source position helpers.
    target_sources(qsnote PRIVATE ../third_party/vtextedit/src/markdowneditor/cmarkadapter.cpp)
endif ()

target_include_directories(qsnote PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(qsnote PRIVATE qsnote_miniz qsnote_chm litehtml Qt6::QuickWidgets Qt6::Pdf qsnote_i18n SingleApplication Qt6::Core Qt6::Core5Compat Qt6::Gui Qt6::Widgets Qt6::Svg Qt6::Network Qt6::Xml Qt6::Concurrent VTextEdit cmark VSyntaxHighlighting qsnote_tree_sitter)
target_compile_definitions(qsnote PRIVATE APP_VERSION="${APP_VERSION}")

find_package(Python3 REQUIRED COMPONENTS Interpreter)
file(GLOB_RECURSE QSNOTE_USER_DOCS_INPUTS CONFIGURE_DEPENDS
        "${PROJECT_SOURCE_DIR}/docs/user/*.md"
        "${PROJECT_SOURCE_DIR}/docs/assets/*")
set(QSNOTE_USER_DOCS_SCRIPT "${PROJECT_SOURCE_DIR}/scripts/build-user-docs.py")
set(QSNOTE_USER_DOCS_OUTPUT_DIR "${CMAKE_CURRENT_BINARY_DIR}/docs")
set(QSNOTE_USER_DOCS_SYNC_COMMANDS)
if (WIN32)
    list(APPEND QSNOTE_USER_DOCS_SYNC_COMMANDS
            COMMAND "${CMAKE_COMMAND}" -E remove_directory "$<TARGET_FILE_DIR:qsnote>/docs"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${QSNOTE_USER_DOCS_OUTPUT_DIR}"
                    "$<TARGET_FILE_DIR:qsnote>/docs")
elseif (APPLE)
    list(APPEND QSNOTE_USER_DOCS_SYNC_COMMANDS
            COMMAND "${CMAKE_COMMAND}" -E remove_directory "$<TARGET_BUNDLE_CONTENT_DIR:qsnote>/Resources/docs"
            COMMAND "${CMAKE_COMMAND}" -E copy_directory
                    "${QSNOTE_USER_DOCS_OUTPUT_DIR}"
                    "$<TARGET_BUNDLE_CONTENT_DIR:qsnote>/Resources/docs")
endif ()
add_custom_command(
        OUTPUT "${QSNOTE_USER_DOCS_OUTPUT_DIR}/index.html"
        COMMAND "${Python3_EXECUTABLE}" "${QSNOTE_USER_DOCS_SCRIPT}"
                --docs-root "${PROJECT_SOURCE_DIR}/docs"
                --output-dir "${QSNOTE_USER_DOCS_OUTPUT_DIR}"
                --version "${APP_VERSION}"
                --qsnote "$<TARGET_FILE:qsnote>"
        ${QSNOTE_USER_DOCS_SYNC_COMMANDS}
        DEPENDS qsnote "${QSNOTE_USER_DOCS_SCRIPT}" ${QSNOTE_USER_DOCS_INPUTS}
        COMMENT "Generating static HTML user documentation with qsnote..."
        VERBATIM
)
add_custom_target(qsnote_user_docs ALL DEPENDS "${QSNOTE_USER_DOCS_OUTPUT_DIR}/index.html")

if (WIN32)
    configure_file(resources/windows-runtime.qrc.in windows-runtime.qrc @ONLY)
    target_sources(qsnote PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/windows-runtime.qrc")
    if (MSVC)
        # App-local CRT for qsnote in the portable package.
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION "${CMAKE_INSTALL_BINDIR}")
        include(InstallRequiredSystemLibraries)
    endif ()
    target_link_libraries(qsnote PRIVATE shell32)
    add_custom_command(TARGET qsnote POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                    $<TARGET_FILE:VTextEdit> $<TARGET_FILE_DIR:qsnote>
            VERBATIM)
    install(DIRECTORY "${QSNOTE_USER_DOCS_OUTPUT_DIR}/"
            DESTINATION "${CMAKE_INSTALL_BINDIR}/docs")
endif ()

set_target_properties(qsnote PROPERTIES
        MACOSX_BUNDLE_BUNDLE_NAME "qsnote"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.qiushao.qsnote"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${APP_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "${APP_VERSION}"
)

if (UNIX AND NOT APPLE)
    set_target_properties(qsnote PROPERTIES INSTALL_RPATH "$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
elseif (APPLE)
    target_link_libraries(qsnote PRIVATE "-framework AppKit")
    set_target_properties(qsnote PROPERTIES
            INSTALL_RPATH "@executable_path/../Frameworks"
            MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/Info.plist.in"
            MACOSX_BUNDLE_ICON_FILE "qsnote.icns")
    set(app_icon "${CMAKE_CURRENT_BINARY_DIR}/qsnote.icns")
    add_custom_command(OUTPUT "${app_icon}"
            COMMAND bash "${PROJECT_SOURCE_DIR}/scripts/macos-create-icon.sh" "${app_icon}"
            DEPENDS resources/icons/qsnote.png "${PROJECT_SOURCE_DIR}/scripts/macos-create-icon.sh"
            VERBATIM)
    set_source_files_properties("${app_icon}" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    target_sources(qsnote PRIVATE "${app_icon}")
    install(DIRECTORY "${QSNOTE_USER_DOCS_OUTPUT_DIR}/"
            DESTINATION "qsnote.app/Contents/Resources/docs")
endif ()

install(TARGETS qsnote
        BUNDLE DESTINATION .
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    install(FILES resources/qsnote.desktop
            DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
    install(FILES resources/icons/qsnote.png
            DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/128x128/apps)
    install(DIRECTORY "${QSNOTE_USER_DOCS_OUTPUT_DIR}/"
            DESTINATION "${CMAKE_INSTALL_DATADIR}/qsnote/docs")
    configure_file("${PROJECT_SOURCE_DIR}/cmake/UpdateIconCache.cmake.in"
            "${CMAKE_CURRENT_BINARY_DIR}/UpdateIconCache.cmake" @ONLY)
    install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/UpdateIconCache.cmake")
endif ()

if (BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(test_sitepublisher EXCLUDE_FROM_ALL ../tests/sitepublisher.cpp core/SitePublisher.cpp)
    target_include_directories(test_sitepublisher PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(test_sitepublisher PRIVATE Qt6::Test)

    get_target_property(test_sources qsnote SOURCES)
    list(REMOVE_ITEM test_sources main.cpp)
    get_target_property(test_libraries qsnote LINK_LIBRARIES)
    add_library(qsnote_test_objects OBJECT EXCLUDE_FROM_ALL ${test_sources})
    target_include_directories(qsnote_test_objects PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_compile_definitions(qsnote_test_objects PRIVATE APP_VERSION="${APP_VERSION}")
    target_link_libraries(qsnote_test_objects PUBLIC ${test_libraries})
    foreach(test IN ITEMS epub livepreview)
        add_executable(test_${test} EXCLUDE_FROM_ALL ../tests/${test}.cpp)
        target_link_libraries(test_${test} PRIVATE Qt6::Test qsnote_test_objects qsnote_i18n)
    endforeach()
endif ()
