include("${CONSULATE_ROOT}/cmake/backend_baremetal.cmake")
set(UF2_OUTPUT_DIR "${PROJECT_SOURCE_DIR}/output")

# <Name>DemoBareMetal.uf2 (the suffix is Consulate's) for BOOTSEL and <Name>App.rpimg for its bootloader.
function(add_pedal NAME)
  add_rp2040_demo(${NAME} SOURCES Main.cpp USB_STDIO)
  add_rp2040_bootloaded_app(${NAME} SOURCES Main.cpp USB_STDIO)
  foreach(TARGET_NAME ${NAME}DemoBareMetal ${NAME}AppObjects)
    target_link_libraries(${TARGET_NAME} PRIVATE pedal)
    target_compile_definitions(${TARGET_NAME} PRIVATE ${ARGN})
    target_compile_options(${TARGET_NAME} PRIVATE -O2)  # the audio code; the build type's -Os would cost cycles
  endforeach()
endfunction()

add_pedal(PedalAdcPwm PEDAL_I2S=0)
add_pedal(PedalI2s PEDAL_I2S=1)
