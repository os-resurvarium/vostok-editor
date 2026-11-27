# VostokTests.exe: unit tests of editor_modules without game files, window or device; output in build/<preset>/tests,
# not bin/ (the package takes the editor from bin). Run: build\<preset>\tests\VostokTests.exe [part of a test name]
file(GLOB test_sources CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*.cpp")
add_executable(VostokTests ${test_sources})
target_compile_options(VostokTests PRIVATE ${VOSTOK_WARNINGS})
target_link_libraries(VostokTests PRIVATE editor_modules)
target_compile_definitions(VostokTests PRIVATE VOSTOK_TEST_FIXTURES="${PROJECT_SOURCE_DIR}/tests/fixtures"
                           VOSTOK_TEST_DATA="${PROJECT_SOURCE_DIR}/data" VOSTOK_TEST_FONTS="${PROJECT_SOURCE_DIR}/external/fonts")
set_target_properties(VostokTests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests")
