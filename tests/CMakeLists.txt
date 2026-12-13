include(CTest)

set(CMAKE_INCLUDE_CURRENT_DIR ON)
set(CMAKE_AUTOMOC ON)

set(LMMS_TESTS
	src/core/ArrayVectorTest.cpp
	src/core/AudioBufferTest.cpp
	src/core/AutomatableModelTest.cpp
	src/core/DelayLineTest.cpp
	src/core/LatencyTest.cpp
	src/core/LoudnessMeterTest.cpp
	src/core/MathTest.cpp
	src/core/ProjectVersionTest.cpp
	src/core/RelativePathsTest.cpp
	src/core/TimelineTest.cpp
	src/tracks/AutomationTrackTest.cpp
)

foreach(LMMS_TEST_SRC IN LISTS LMMS_TESTS)
	# TODO CMake 3.20: Use cmake_path
	get_filename_component(LMMS_TEST_NAME ${LMMS_TEST_SRC} NAME_WE)

	add_executable(${LMMS_TEST_NAME} ${LMMS_TEST_SRC})
	add_test(NAME ${LMMS_TEST_NAME} COMMAND ${LMMS_TEST_NAME})

	# TODO CMake 3.12: Propagate usage requirements by linking to lmmsobjs
	target_include_directories(${LMMS_TEST_NAME} PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)

	target_static_libraries("${LMMS_TEST_NAME}" PRIVATE lmmsobjs)
	target_link_libraries(${LMMS_TEST_NAME} PRIVATE
		${QT_LIBRARIES}
		${QT_QTTEST_LIBRARY}
	)

	target_compile_features(${LMMS_TEST_NAME} PRIVATE cxx_std_20)
	target_compile_definitions(${LMMS_TEST_NAME} PRIVATE LMMS_TESTING)
endforeach()

# libFuzzer targets for untrusted-input parsers. Build with Clang and
# coverage instrumentation for all code under test, e.g.:
#   CC=clang CXX=clang++ cmake -DWANT_FUZZING=ON \
#     -DCMAKE_CXX_FLAGS=-fsanitize=fuzzer-no-link,address \
#     -DCMAKE_C_FLAGS=-fsanitize=fuzzer-no-link,address
if(WANT_FUZZING)
	if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang" OR WIN32)
		message(FATAL_ERROR "WANT_FUZZING requires Clang (libFuzzer) on a "
			"non-Windows platform, but the compiler is "
			"${CMAKE_CXX_COMPILER_ID}")
	endif()

	foreach(LMMS_FUZZ_TARGET FuzzProjectVersion FuzzDataFile)
		add_executable(${LMMS_FUZZ_TARGET} fuzz/${LMMS_FUZZ_TARGET}.cpp)

		target_include_directories(${LMMS_FUZZ_TARGET} PRIVATE $<TARGET_PROPERTY:lmmsobjs,INCLUDE_DIRECTORIES>)
		target_static_libraries("${LMMS_FUZZ_TARGET}" PRIVATE lmmsobjs)
		target_link_libraries(${LMMS_FUZZ_TARGET} PRIVATE ${QT_LIBRARIES})
		target_compile_features(${LMMS_FUZZ_TARGET} PRIVATE cxx_std_20)
		target_compile_definitions(${LMMS_FUZZ_TARGET} PRIVATE LMMS_TESTING)
		target_link_options(${LMMS_FUZZ_TARGET} PRIVATE -fsanitize=fuzzer,address)
	endforeach()
endif()
