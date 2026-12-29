# The functions of the sources that a test does not use, and what they need, are left out by --gc-sections.
add_executable(repro_53 repro_53.c ../../src/device/device_host.c ../../src/device/interrupt_controller.c
  ../../src/device/bcm2837_interrupts.c ../../src/device/gic.c ../../src/device/mmio_region.c)
armv8a_target(repro_53)
target_compile_options(repro_53 PRIVATE -ffunction-sections -fdata-sections)
target_link_options(repro_53 PRIVATE -Wl,--gc-sections)
target_link_libraries(repro_53 PRIVATE athrill_armv8a_config)
foreach(case bcm-three-cells-64 bcm-three-cells-192 gic-two-cells-sgi gic-two-cells-ppi number-settings map-grows)
  add_test(NAME repro_53-${case} COMMAND repro_53 ${case})
  set_tests_properties(repro_53-${case} PROPERTIES TIMEOUT 20)
endforeach()
