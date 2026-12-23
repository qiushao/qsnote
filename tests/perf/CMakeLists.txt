find_package(Qt6 REQUIRED COMPONENTS Test)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
target_sources(qsnote_perf PRIVATE RiskBenchmark.cpp)
target_sources(qsnote_perf PRIVATE ArticleProbe.cpp)
target_sources(qsnote_perf PRIVATE ReadingProbe.cpp ../../src/ui/ReadingView.cpp)
set(vte_tests "${PROJECT_SOURCE_DIR}/third_party/vtextedit/tests")
foreach(suite IN ITEMS test_textfolding test_markdownfolding test_markdownparser test_markdowneditor test_previewscrollstability)
    add_subdirectory("${vte_tests}/${suite}" ${suite})
    set_target_properties(${suite} PROPERTIES CXX_CLANG_TIDY "")
endforeach()
target_link_libraries(test_markdownfolding PRIVATE Qt6::Network Qt6::Core5Compat)
add_test(NAME editor_replay COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" replay)
target_include_directories(test_markdownparser PRIVATE "${PROJECT_BINARY_DIR}/third_party/vtextedit/libs/cmark/src")

add_test(NAME source_editors COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" sources)
add_executable(source_tree_test SourceTreeTest.cpp ../../src/core/SourceOutline.cpp ../../src/core/SourceLanguage.cpp ../../src/core/SourceTree.cpp)
target_include_directories(source_tree_test PRIVATE ../../src)
target_link_libraries(source_tree_test PRIVATE Qt6::Core qsnote_tree_sitter)
add_test(NAME source_tree_test COMMAND source_tree_test)

add_test(NAME web_preview COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" preview)
add_test(NAME card_cache COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" card-cache)
add_test(NAME inplace_preview COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" inplace)
add_test(NAME preview_cycles COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" cycles)
set(tab_cases tabs-empty)
foreach(count IN ITEMS 1 3 8)
    list(APPEND tab_cases tabs-plain-${count} tabs-cpp-${count} tabs-math-${count})
endforeach()
foreach(case IN LISTS tab_cases)
    add_test(NAME ${case} COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
            --build "${CMAKE_BINARY_DIR}" ${case})
endforeach()
add_test(NAME startup_session COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" session)
add_test(NAME directory_changes COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" directory)
add_test(NAME text_search COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" find search)
add_test(NAME article_export COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" export)
add_test(NAME todo_list COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" todo)
find_program(CHMCMD chmcmd)
if (CHMCMD)
    add_test(NAME chm_export COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
            --build "${CMAKE_BINARY_DIR}" chm-export)
endif()
add_test(NAME render_docs COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/render_docs.py" "$<TARGET_FILE:qsnote>")
find_program(GHOSTSCRIPT gs)
if (CHMCMD AND GHOSTSCRIPT)
    add_test(NAME ebook_readers COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
            --build "${CMAKE_BINARY_DIR}" readers)
    set_tests_properties(ebook_readers PROPERTIES ENVIRONMENT "QT_QUICK_BACKEND=software")
endif()

add_executable(large_text_test LargeTextTest.cpp ../../src/core/LargeTextBuffer.cpp ../../src/core/TextEncoding.cpp)
target_include_directories(large_text_test PRIVATE ../../src)
target_link_libraries(large_text_test PRIVATE Qt6::Core Qt6::Core5Compat)
add_test(NAME large_text_buffer COMMAND large_text_test)
add_test(NAME large_text_window COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" windowed)
add_test(NAME large_text_files COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/run.py"
        --build "${CMAKE_BINARY_DIR}" big bigbook)
