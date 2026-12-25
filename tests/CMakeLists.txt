include(FetchContent)
FetchContent_Declare(
  googletest
  URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
  FIND_PACKAGE_ARGS NAMES GTest
)
FetchContent_MakeAvailable(googletest)
include(GoogleTest)

add_executable(pedal-tests TestEffects.cpp TestEngine.cpp TestControls.cpp TestConvert.cpp TestAdcPwmStream.cpp)
target_link_libraries(pedal-tests PRIVATE pedal GTest::gtest_main)
# The sanitizer turns any overflow in the fixed-point code into a failing test.
target_compile_options(pedal-tests PRIVATE -Wall -Wextra -Wpedantic -Werror -fsanitize=undefined
                       -fno-sanitize-recover=undefined)
target_link_options(pedal-tests PRIVATE -fsanitize=undefined)
gtest_discover_tests(pedal-tests)
