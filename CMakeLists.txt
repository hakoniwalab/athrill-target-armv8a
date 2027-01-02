cmake_minimum_required(VERSION 3.16)
project(athrill_target_armv8a VERSION 0.3.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
include(GNUInstallDirs)
include(CTest)
find_package(Threads REQUIRED)

# The cores in threads of their own, with DEBUG_FUNC_PARALLEL_CORES 1 (docs/design.md)
set(ATHRILL_TARGET_SUPPORTS_PARALLEL_CORES ON)
if(NOT WIN32 AND NOT ATHRILL_ENABLE_MULTI_INSTANCE)
  option(ATHRILL_ENABLE_PARALLEL_CORES "Offer to run the cores of a machine in threads of their own" ON)
endif()
# The Athrill core and the Arm pseudo-code, next to this checkout.
set(ATHRILL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../athrill" CACHE PATH "Athrill core checkout")
get_filename_component(ATHRILL_SOURCE_DIR "${ATHRILL_SOURCE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
set(ATHRILL_ARM_COMMON_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../athrill-arm-common" CACHE PATH "athrill-arm-common checkout")
get_filename_component(ATHRILL_ARM_COMMON_DIR "${ATHRILL_ARM_COMMON_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
if(NOT EXISTS "${ATHRILL_ARM_COMMON_DIR}/include/arm_common/a64_profile.h")
  message(FATAL_ERROR "athrill-arm-common with the A64 pseudo-code is required: set ATHRILL_ARM_COMMON_DIR (${ATHRILL_ARM_COMMON_DIR})")
endif()
# Several machines in one process (athrill3 --machine), and the library for athrill3 --machine --cpu
set(ATHRILL_TARGET_SUPPORTS_MULTI_INSTANCE ON)
set(ATHRILL_TARGET_HAS_INITIAL_MPU_MAP ON)
set(ATHRILL_TARGET_HAS_CONSOLE_INPUT ON)
set(ATHRILL_TARGET_HAS_STATE ON)
add_compile_definitions(ATHRILL_TARGET_HAS_STATE)
set(ATHRILL_ADDRESS_WIDTH 64 CACHE STRING "Athrill bus address width" FORCE)
include("${ATHRILL_SOURCE_DIR}/cmake/AthrillCore.cmake")
# The Devicetree runtime and the device models, without their own tests.
set(ATHRILL_DEVICE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../athrill-device" CACHE PATH "athrill-device checkout")
get_filename_component(ATHRILL_DEVICE_DIR "${ATHRILL_DEVICE_DIR}" ABSOLUTE BASE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
if(NOT EXISTS "${ATHRILL_DEVICE_DIR}/include/athrill_device_if.h")
  message(FATAL_ERROR "athrill-device is required: set ATHRILL_DEVICE_DIR (${ATHRILL_DEVICE_DIR})")
endif()
# Models are left out of a tick that does nothing for them, with DEVICE_CONFIG_DEVICE_TICK_SKIP 1.
set(ATHRILL_DEVICE_ENABLE_TICK_SKIP ON CACHE BOOL "Tick skipping in athrill-device")
set(_build_testing "${BUILD_TESTING}")
set(BUILD_TESTING OFF)
if(_build_testing AND ATHRILL_ENABLE_MULTI_INSTANCE)
  set(ATHRILL_DEVICE_BUILD_BUS ON)		# test/snapshot_bus
endif()
add_subdirectory("${ATHRILL_DEVICE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/athrill-device" EXCLUDE_FROM_ALL)
set(BUILD_TESTING "${_build_testing}")
set(ATHRILL_TARGET_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/src")
# Up to this many clocks without a device tick while no device event is due.
add_compile_definitions(ATHRILL_TARGET_BATCH_CLOCKS=8192U)
# Several cores run in turn, each up to this many clocks (docs/design.md).
add_compile_definitions(ATHRILL_TARGET_MULTI_CORE_BATCH ATHRILL_TARGET_CORE_ROUND_CLOCKS=1024U)

add_library(athrill_armv8a_config INTERFACE)
target_compile_definitions(athrill_armv8a_config INTERFACE
    CPUEMU_CLOCK_BUG_FIX SEARCH_REGION_OPTIMIZE DISABLE_BUS_ACCESS_LOG
    OPTIMIZE_USE_ONLY_1CPU MINIMUM_DEVICE_CONFIG DISABLE_DEVICE_VDEV DISABLE_CAN)
target_link_libraries(athrill_armv8a_config INTERFACE Threads::Threads m ${CMAKE_DL_LIBS})

set(ARMV8A_INCLUDES
    "${ATHRILL_SRC_DIR}" "${ATHRILL_SRC_DIR}/lib/dwarf"
    "${ATHRILL_SRC_DIR}/cpu" "${ATHRILL_SRC_DIR}/device/mpu"
    "${ATHRILL_SRC_DIR}/debugger/interaction" "${ATHRILL_SRC_DIR}/debugger/interaction/inc"
    "${ATHRILL_SRC_DIR}/debugger/executor" "${ATHRILL_SRC_DIR}/main"
    "${ATHRILL_ARM_COMMON_DIR}/include" "${ATHRILL_DEVICE_DIR}/include"
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu" "${ATHRILL_TARGET_SOURCE_DIR}/cpu/config"
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu/decoder" "${ATHRILL_TARGET_SOURCE_DIR}/cpu/exec"
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu/jit"
    "${ATHRILL_TARGET_SOURCE_DIR}/device"
    "${ATHRILL_TARGET_SOURCE_DIR}/debugger/interaction/inc")
function(armv8a_target name)
  athrill_apply_common_settings(${name})
  target_include_directories(${name} PRIVATE ${ARMV8A_INCLUDES})
  target_include_directories(${name} SYSTEM PRIVATE "${ATHRILL_SRC_DIR}/bus")
  target_link_libraries(${name} PRIVATE athrill_armv8a_config)
endfunction()

add_library(athrill_main STATIC ${ATHRILL_MAIN_SOURCES})
armv8a_target(athrill_main)
target_link_libraries(athrill_main PUBLIC ${ATHRILL_HAKONIWA_LIBRARIES})

add_library(athrill_cui STATIC ${ATHRILL_CUI_SOURCES})
target_include_directories(athrill_cui PRIVATE "${ATHRILL_SRC_DIR}/debugger/executor/concrete_executor/target")
armv8a_target(athrill_cui)

set(ARMV8A_JIT_SOURCES)
if(ATHRILL_ENABLE_JIT)
  set(ARMV8A_JIT_SOURCES src/cpu/jit/a64_jit.c src/cpu/jit/a64_jit_emit.c src/cpu/jit/a64_jit_gen.c
    src/cpu/jit/a64_jit_simd.c src/cpu/jit/aarch32_jit_emit.c src/cpu/jit/arm_jit_gen.c src/cpu/jit/thumb_jit_gen.c)
  set_source_files_properties(${ARMV8A_JIT_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
endif()
set(ARMV8A_PARALLEL_SOURCES)
if(ATHRILL_ENABLE_PARALLEL_CORES)
  set(ARMV8A_PARALLEL_SOURCES src/cpu/exec/a64_parallel.c)
  set_source_files_properties(${ARMV8A_PARALLEL_SOURCES} PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")
endif()
add_library(athrill_armv8a_cpu STATIC ${ARMV8A_JIT_SOURCES} ${ARMV8A_PARALLEL_SOURCES} ${ATHRILL_JIT_SOURCES}
  src/cpu/config/cpu_config.c
  src/cpu/decoder/a64_decode.c
  src/cpu/decoder/a64_sysreg.c
  src/cpu/decoder/arm_decode.c
  src/cpu/decoder/thumb_decode.c
  src/cpu/exec/a64_exec.c
  src/cpu/exec/a64_gen.c
  src/cpu/exec/aarch32_exec.c
  src/cpu/exec/aarch32_memory.c
  src/cpu/exec/aarch32_system.c
  src/cpu/exec/arm_gen.c
  src/cpu/exec/thumb_gen.c
  src/cpu/exec/armv8a_memory.c
  src/cpu/exec/armv8a_psci.c
  src/cpu/exec/armv8a_state.c
  src/cpu/exec/armv8a_system.c
  src/cpu/exec/armv8a_timer.c
  src/cpu/exec/armv8a_tlb.c
  "${ATHRILL_SRC_DIR}/lib/dbg_log.c")
armv8a_target(athrill_armv8a_cpu)
set_source_files_properties(src/cpu/config/cpu_config.c src/cpu/decoder/a64_decode.c src/cpu/decoder/a64_sysreg.c src/cpu/exec/aarch32_exec.c
  src/cpu/decoder/arm_decode.c src/cpu/exec/arm_gen.c src/cpu/exec/aarch32_system.c
  src/cpu/decoder/thumb_decode.c src/cpu/exec/thumb_gen.c src/cpu/exec/aarch32_memory.c
  src/cpu/exec/armv8a_psci.c
  src/cpu/exec/a64_exec.c src/cpu/exec/a64_gen.c src/cpu/exec/armv8a_memory.c src/cpu/exec/armv8a_state.c src/cpu/exec/armv8a_system.c src/cpu/exec/armv8a_timer.c src/cpu/exec/armv8a_tlb.c
  PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")

add_library(athrill_armv8a_device STATIC ${ATHRILL_DEVICE_COMMON_SOURCES} ${ATHRILL_DEVICE_THREAD_SOURCES}
  src/device/device.c
  src/device/device_host.c
  src/device/device_tree.c
  src/device/bcm2837_interrupts.c
  src/device/gic.c
  src/device/interrupt_controller.c
  src/device/mmio_region.c
  src/debugger/executor/concrete_executor/dbg_target_cpu.c
  src/debugger/executor/concrete_executor/dbg_target_serial.c)
target_include_directories(athrill_armv8a_device PRIVATE
  "${ATHRILL_SRC_DIR}/device/peripheral/target" "${ATHRILL_SRC_DIR}/device/peripheral/serial/fifo"
  "${ATHRILL_APL_DIR}/include")
armv8a_target(athrill_armv8a_device)
target_link_libraries(athrill_armv8a_device PRIVATE athrill_armv8a_cpu athrill_device)
set_source_files_properties(src/device/device.c src/device/device_host.c src/device/device_tree.c src/device/gic.c
  src/device/bcm2837_interrupts.c src/device/interrupt_controller.c
  src/device/mmio_region.c PROPERTIES COMPILE_OPTIONS "-Wall;-Wextra")

add_library(athrill_bus STATIC ${ATHRILL_BUS_SOURCES})
armv8a_target(athrill_bus)
add_library(athrill_loader STATIC ${ATHRILL_LOADER_SOURCES})
armv8a_target(athrill_loader)
add_library(athrill_mpu STATIC ${ATHRILL_MPU_SOURCES} src/cpu/config/mpu_config.c)
target_include_directories(athrill_mpu PRIVATE "${ATHRILL_SRC_DIR}/device/peripheral/serial/fifo" "${ATHRILL_SRC_DIR}/lib/dwarf/data_type")
armv8a_target(athrill_mpu)
add_library(athrill_std STATIC ${ATHRILL_STD_COMMON_SOURCES} ${ATHRILL_STD_POSIX_SOURCES})
armv8a_target(athrill_std)

add_executable(athrill3 "${ATHRILL_MAIN_ENTRY_SOURCE}")
armv8a_target(athrill3)
set(ARMV8A_EXECUTABLE_LIBRARIES athrill_main athrill_cui athrill_armv8a_cpu
  athrill_armv8a_device athrill_bus athrill_loader athrill_mpu athrill_std athrill_armv8a_config)
target_link_libraries(athrill3 PRIVATE ${ARMV8A_EXECUTABLE_LIBRARIES})
if(ATHRILL_HAKONIWA_RPATH)
  set_target_properties(athrill3 PROPERTIES BUILD_RPATH "${ATHRILL_HAKONIWA_RPATH}" INSTALL_RPATH "${ATHRILL_HAKONIWA_RPATH}")
endif()
install(TARGETS athrill3 RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
# The same as a library, for athrill3 --machine --cpu (docs/multi-instance.md in the core).
if(ATHRILL_BUILD_CPU_MODULE)
  athrill_add_cpu_module(athrill-cpu-armv8a ${ARMV8A_EXECUTABLE_LIBRARIES})
  armv8a_target(athrill-cpu-armv8a)
endif()

if(BUILD_TESTING)
  find_package(Python3 COMPONENTS Interpreter REQUIRED)
  foreach(generator generate_glue generate_insn_tests generate_fpsimd_tests generate_exception_tests generate_test_dtb)
    add_test(NAME ${generator}-up-to-date
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/${generator}.py" --check)
  endforeach()
  if(ATHRILL_INSTRUCTIONS_JSON)
    add_test(NAME generate_aarch32-up-to-date
      COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/tools/generate_aarch32.py"
        --check --common "${ATHRILL_ARM_COMMON_DIR}" "${ATHRILL_INSTRUCTIONS_JSON}")
  endif()
  add_test(NAME raspberry-pi-os
    COMMAND "${CMAKE_COMMAND}" -E env "ATHRILL3=$<TARGET_FILE:athrill3>"
      "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/raspberry_pi_os/test_boot.py")
  # The shell-script tests start by themselves, on Windows with the sh of Git for
  # Windows; without one they are not registered.
  set(ARMV8A_TEST_SH)
  if(WIN32)
    find_program(ARMV8A_TEST_SH_EXECUTABLE NAMES sh
      HINTS "$ENV{ProgramFiles}/Git/bin" "$ENV{ProgramFiles}/Git/usr/bin")
    set(ARMV8A_TEST_SH "${ARMV8A_TEST_SH_EXECUTABLE}")
    if(NOT ARMV8A_TEST_SH_EXECUTABLE)
      message(STATUS "shell-script tests not registered: no sh (Git for Windows)")
    endif()
  endif()
  # A test of athrill3, and with ATHRILL_ENABLE_JIT the same with the JIT: code
  # is translated when it was visited more often than threshold.
  function(add_athrill_test name threshold)
    if(WIN32 AND NOT ARMV8A_TEST_SH_EXECUTABLE)
      return()
    endif()
    add_test(NAME ${name} COMMAND ${ARGN})
    if(ATHRILL_ENABLE_JIT)
      add_test(NAME ${name}-jit COMMAND ${ARGN})
      set_tests_properties(${name}-jit PROPERTIES ENVIRONMENT "ATHRILL_TEST_JIT=${threshold}")
    endif()
  endfunction()
  foreach(program hello insn fpsimd exception fptrap mmu interrupt tasks uart gpio smp parallel order)
    add_athrill_test(${program} 0 ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> ${program})
    if(TEST ${program})
      set_tests_properties(${program} PROPERTIES TIMEOUT 120)
    endif()
  endforeach()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/mmu/mmu16.elf")
    add_athrill_test(mmu16 0 ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> mmu mmu16)
  endif()
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/psci/psci.elf")
    add_athrill_test(psci 0 ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> psci)
    if(ATHRILL_ENABLE_PARALLEL_CORES)
      add_athrill_test(psci-threads 0 "${CMAKE_COMMAND}" -E env ATHRILL_TEST_PARALLEL=8
        ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> psci)
      set_tests_properties(psci-threads PROPERTIES PROCESSORS 4)
      if(ATHRILL_ENABLE_JIT)
        set_tests_properties(psci-threads-jit PROPERTIES PROCESSORS 4)
      endif()
    endif()
  endif()
  add_test(NAME interrupt-wrong-boards COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/test/interrupt/wrong_boards.py" $<TARGET_FILE:athrill3>)
  if(ATHRILL_ENABLE_MULTI_INSTANCE)
    function(add_test_file name file runs)
      add_test(NAME test-file-${name} COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test/test_files.py" $<TARGET_FILE:athrill3>
        "${CMAKE_CURRENT_SOURCE_DIR}/test/${file}" ${runs})
      set_tests_properties(test-file-${name} PROPERTIES PROCESSORS 3 TIMEOUT 120)
    endfunction()
    add_test_file(echo console_input/echo.test 3)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/console_input/echo.elf")
      set_tests_properties(test-file-echo PROPERTIES DISABLED TRUE)
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux-login.elf")
      add_test_file(login linux/login.test 10)
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux.elf")
      add_test_file(two linux/two.test 3)
    endif()
    # Machines side by side in one process, each as alone
    set(machines "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/machines.py" $<TARGET_FILE:athrill3>)
    add_test(NAME machines COMMAND ${machines})
    set_tests_properties(machines PROPERTIES PROCESSORS 4 TIMEOUT 120)
    if(NOT WIN32)
      set(console_input "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/console_input.py" $<TARGET_FILE:athrill3>)
      add_test(NAME console-input COMMAND ${console_input})
      set_tests_properties(console-input PROPERTIES PROCESSORS 2 TIMEOUT 60 SKIP_RETURN_CODE 77)
      if(ATHRILL_BUILD_CPU_MODULE)
        add_test(NAME console-input-module COMMAND ${console_input} $<TARGET_FILE:athrill-cpu-armv8a>)
        set_tests_properties(console-input-module PROPERTIES PROCESSORS 2 TIMEOUT 60 SKIP_RETURN_CODE 77)
      endif()
    endif()
    # One machine ends, or cannot begin
    add_library(lockstep_device MODULE test/machines_end/lockstep_device.c)
    target_compile_definitions(lockstep_device PRIVATE ATHRILL_DEVICE_STANDALONE_TYPES)
    target_include_directories(lockstep_device PRIVATE $<TARGET_PROPERTY:athrill_device,INTERFACE_INCLUDE_DIRECTORIES>)
    target_link_libraries(lockstep_device PRIVATE Threads::Threads)
    set_target_properties(lockstep_device PROPERTIES PREFIX "" SUFFIX ".so")
    add_test(NAME machines-end COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/machines_end.py"
      $<TARGET_FILE:athrill3> $<TARGET_FILE:lockstep_device>)
    set_tests_properties(machines-end PROPERTIES PROCESSORS 2 TIMEOUT 60)
    if(ATHRILL_ENABLE_JIT)
      add_test(NAME machines-jit COMMAND ${machines} --jit)
      set_tests_properties(machines-jit PROPERTIES PROCESSORS 4 TIMEOUT 120)
    endif()
  endif()
  if(ATHRILL_ENABLE_PARALLEL_CORES)
    # A thread for each core: no two runs are the same, so there are many.
    add_athrill_test(parallel-threads 0 "${CMAKE_COMMAND}" -E env ATHRILL_TEST_PARALLEL=20
      ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> parallel)
    set_tests_properties(parallel-threads PROPERTIES PROCESSORS 4)
    add_athrill_test(order-threads 0 "${CMAKE_COMMAND}" -E env ATHRILL_TEST_PARALLEL=8
      ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> order)
    set_tests_properties(order-threads PROPERTIES PROCESSORS 4)
    if(ATHRILL_ENABLE_JIT)
      # Blocks are made beside the other cores' writes only when code has been visited before.
      add_test(NAME order-threads-jit-visits COMMAND "${CMAKE_COMMAND}" -E env ATHRILL_TEST_PARALLEL=8 ATHRILL_TEST_JIT=2
        ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> order)
      set_tests_properties(parallel-threads-jit order-threads-jit order-threads-jit-visits PROPERTIES PROCESSORS 4)
    endif()
  endif()
  # Snapshots: every member of the state is saved, or docs/state-not-saved.txt says why not.
  get_target_property(state_includes athrill_armv8a_device INCLUDE_DIRECTORIES)
  list(TRANSFORM state_includes PREPEND "-I")
  get_directory_property(state_defines COMPILE_DEFINITIONS)
  list(APPEND state_defines ATHRILL_ENABLE_JIT ATHRILL_ENABLE_PARALLEL_CORES)	# all members, whatever this build has
  list(REMOVE_DUPLICATES state_defines)
  list(TRANSFORM state_defines PREPEND "-D")
  set(state_args
    --spec "${CMAKE_CURRENT_SOURCE_DIR}/docs" ${state_includes} ${state_defines}
    --root armv8a_state.c armv8a_core_state TargetCoreType,CpuRegisterType,A64VectorType,A64FlagsType,A64PstateType,Armv8aExclusiveMonitor
    --root armv8a_psci.c armv8a_psci_state TargetCoreType
    --root device.c target_cpu_state Armv8aDeviceState,TargetCpuStateType
    --root gic.c armv8a_gic_state GicV2Type,GicV2CpuType,GicV2InterruptType
    --root bcm2837_interrupts.c armv8a_bcm2837_state Armv8aBcm2837Tag
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu/exec/armv8a_state.c" "${ATHRILL_TARGET_SOURCE_DIR}/device/device.c"
    "${ATHRILL_TARGET_SOURCE_DIR}/cpu/exec/armv8a_psci.c"
    "${ATHRILL_TARGET_SOURCE_DIR}/device/gic.c" "${ATHRILL_TARGET_SOURCE_DIR}/device/bcm2837_interrupts.c")
  add_test(NAME state-fields COMMAND "${Python3_EXECUTABLE}" -B "${ATHRILL_DEVICE_DIR}/tools/state_fields.py" ${state_args})
  add_test(NAME state-fields-mutations COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/test_state_fields.py"
    "${ATHRILL_DEVICE_DIR}/tools/state_fields.py" ${state_args})
  set_tests_properties(state-fields state-fields-mutations PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
  if(ATHRILL_ENABLE_MULTI_INSTANCE)
    set(jits off)
    if(ATHRILL_ENABLE_JIT)
      list(APPEND jits 0 default)
    endif()
    function(add_snapshot_test program image)
      foreach(jit ${jits})
        add_test(NAME snapshot-${image}-jit-${jit} COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/run.py" $<TARGET_FILE:athrill3> ${program} ${image} ${jit} ${ARGN})
        set_tests_properties(snapshot-${image}-jit-${jit} PROPERTIES TIMEOUT 300)
      endforeach()
    endfunction()
    add_test(NAME snapshot-broken COMMAND "${Python3_EXECUTABLE}" -B
      "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot/broken.py" $<TARGET_FILE:athrill3>)
    set_tests_properties(snapshot-broken PROPERTIES TIMEOUT 300)
    # The cores, the first and the last save in us, how many saves
    add_snapshot_test(snapshot guest 4 100 1100 100 --see event exclusive halted timer)
    add_snapshot_test(smp smp 4 100 24100 40)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/psci/psci.elf")
      add_snapshot_test(psci psci 4 1 41 20)
    endif()
    add_snapshot_test(tasks tasks 1 100 12100 40)
    add_snapshot_test(mmu mmu 1 100 12100 20)
    add_snapshot_test(aarch32 tasks32 1 100 12100 40)
    if(ATHRILL_DEVICE_BUILD_BUS)
      add_dependencies(athrill3 athrill_device_bus)
      foreach(jit ${jits})
        foreach(program uart ethernet)
        add_test(NAME snapshot-bus-${program}-jit-${jit} COMMAND "${Python3_EXECUTABLE}" -B
          "${CMAKE_CURRENT_SOURCE_DIR}/test/snapshot_bus/run.py" $<TARGET_FILE:athrill3> $<TARGET_FILE:athrill_device_bus>
          ${program} ${jit})
        set_tests_properties(snapshot-bus-${program}-jit-${jit} PROPERTIES TIMEOUT 300)
        endforeach()
      endforeach()
    endif()
  endif()
  add_executable(armv8a-bcm2837-interrupts-test test/bcm2837/bcm2837_interrupts_test.c src/device/bcm2837_interrupts.c)
  armv8a_target(armv8a-bcm2837-interrupts-test)
  target_link_libraries(armv8a-bcm2837-interrupts-test PRIVATE athrill_armv8a_config)
  add_test(NAME bcm2837-interrupts COMMAND armv8a-bcm2837-interrupts-test)
  add_executable(armv8a-processor-test test/processor/unit.c test/cpu_fixture.c "${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c")
  armv8a_target(armv8a-processor-test)
  target_link_libraries(armv8a-processor-test PRIVATE athrill_armv8a_cpu athrill_armv8a_config)
  target_compile_options(armv8a-processor-test PRIVATE -Wall -Wextra)
  add_test(NAME processors COMMAND armv8a-processor-test)
  if(ATHRILL_ENABLE_PARALLEL_CORES)
    add_executable(armv8a-a76-threads test/a76/threads.c test/cpu_fixture.c "${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c")
    armv8a_target(armv8a-a76-threads)
    target_link_libraries(armv8a-a76-threads PRIVATE athrill_armv8a_cpu athrill_armv8a_config)
    target_compile_options(armv8a-a76-threads PRIVATE -Wall -Wextra)
    add_test(NAME a76-threads COMMAND armv8a-a76-threads)
    set_tests_properties(a76-threads PROPERTIES PROCESSORS 4 TIMEOUT 10)
  endif()
  add_executable(armv8a-psci-test test/psci/unit.c test/cpu_fixture.c "${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c")
  armv8a_target(armv8a-psci-test)
  target_link_libraries(armv8a-psci-test PRIVATE athrill_armv8a_cpu athrill_armv8a_config)
  target_compile_options(armv8a-psci-test PRIVATE -Wall -Wextra)
  add_test(NAME psci-unit COMMAND armv8a-psci-test)
  add_executable(armv8a-aarch32-test test/aarch32/unit.c test/cpu_fixture.c "${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c")
  armv8a_target(armv8a-aarch32-test)
  target_link_libraries(armv8a-aarch32-test PRIVATE athrill_armv8a_cpu athrill_armv8a_config)
  target_compile_options(armv8a-aarch32-test PRIVATE -Wall -Wextra)
  add_test(NAME aarch32-exceptions COMMAND armv8a-aarch32-test)
  add_athrill_test(aarch32 0 ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> aarch32)
  add_athrill_test(aarch32-insn 0 ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> aarch32 insn)
  foreach(image system tasks32 vfp neon)
    add_athrill_test(aarch32-${image} 0 ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/run.sh" $<TARGET_FILE:athrill3> aarch32 ${image})
  endforeach()
  if(ATHRILL_ENABLE_JIT OR CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
    set(a76_words "${CMAKE_CURRENT_BINARY_DIR}/a76_words.h")
    set(a76_asm "${CMAKE_CURRENT_BINARY_DIR}/a76_words.S")
    add_custom_command(OUTPUT "${a76_words}" "${a76_asm}"
      COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/a76/words.py" "${a76_words}" "${a76_asm}"
      DEPENDS test/a76/words.py VERBATIM)
    add_library(armv8a-a76-model STATIC test/a76/model.c "${a76_words}")
    target_include_directories(armv8a-a76-model PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_options(armv8a-a76-model PRIVATE -Wall -Wextra)
  endif()
  if(CMAKE_SYSTEM_PROCESSOR MATCHES "^(arm64|aarch64)$")
    enable_language(ASM)
    add_executable(armv8a-a76-native test/a76/native.c "${a76_asm}")
    target_link_libraries(armv8a-a76-native PRIVATE armv8a-a76-model)
    add_test(NAME a76-native COMMAND armv8a-a76-native)
    set_tests_properties(a76-native PROPERTIES SKIP_RETURN_CODE 77)
  endif()
  if(ATHRILL_ENABLE_JIT)
    # The JIT against the interpreter: random programs, instruction by instruction.
    add_executable(armv8a-jit-diff-test test/jit/jit_diff_test.c test/cpu_fixture.c "${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c")
    armv8a_target(armv8a-jit-diff-test)
    target_link_libraries(armv8a-jit-diff-test PRIVATE athrill_armv8a_cpu athrill_armv8a_config)
    add_test(NAME jit-diff COMMAND armv8a-jit-diff-test)
    add_executable(armv8a-a76-test test/a76/unit.c test/cpu_fixture.c "${ATHRILL_SRC_DIR}/main/athrill_idle_spin_halt.c")
    armv8a_target(armv8a-a76-test)
    target_link_libraries(armv8a-a76-test PRIVATE athrill_armv8a_cpu athrill_armv8a_config armv8a-a76-model)
    add_test(NAME a76-instructions COMMAND armv8a-a76-test)
  endif()
  # Linux is GPL and not in this repository: the test is there after test/linux/build.sh.
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux-raspi4.elf")
    foreach(board virt raspi4)
      add_athrill_test(linux-${board} 16
        ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/run_athrill.sh" $<TARGET_FILE:athrill3> ${board})
    endforeach()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux-raspizero2w-smp.elf")
      foreach(board raspizero2w raspizero2w-smp)
        add_athrill_test(linux-${board} 16
          ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/run_athrill.sh" $<TARGET_FILE:athrill3> ${board})
      endforeach()
    endif()
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux-raspi4-smp.elf")
      foreach(board virt-smp raspi4-smp)
        add_athrill_test(linux-${board} 16
          ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/run_athrill.sh" $<TARGET_FILE:athrill3> ${board})
      endforeach()
    endif()
    if(ATHRILL_ENABLE_PARALLEL_CORES AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux-raspi4-stress.elf")
      foreach(board virt raspi4)
        add_athrill_test(linux-${board}-threads 16
          ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/run_parallel.sh" $<TARGET_FILE:athrill3> ${board} 3)
        set_tests_properties(linux-${board}-threads PROPERTIES PROCESSORS 4)
        if(ATHRILL_ENABLE_JIT)
          set_tests_properties(linux-${board}-threads-jit PROPERTIES PROCESSORS 4)
        endif()
      endforeach()
      add_athrill_test(linux-network-threads 16 "${CMAKE_COMMAND}" -E env ATHRILL_TEST_PARALLEL=3
        "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/network.py" athrill $<TARGET_FILE:athrill3>)
      set_tests_properties(linux-network-threads PROPERTIES PROCESSORS 4)
      if(ATHRILL_ENABLE_JIT)
        set_tests_properties(linux-network-threads-jit PROPERTIES PROCESSORS 4)
      endif()
    endif()
    add_athrill_test(linux-network 16
      "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/network.py" athrill $<TARGET_FILE:athrill3>)
  endif()
  foreach(board raspi5 raspi5-smp)
    if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux-${board}.elf")
      add_athrill_test(linux-${board} 16
        ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/run_athrill.sh" $<TARGET_FILE:athrill3> ${board})
    endif()
  endforeach()
  if(ATHRILL_ENABLE_PARALLEL_CORES AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux-raspi5-stress.elf")
    add_athrill_test(linux-raspi5-threads 16
      ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/run_parallel.sh" $<TARGET_FILE:athrill3> raspi5 3)
    set_tests_properties(linux-raspi5-threads PROPERTIES PROCESSORS 4)
    if(ATHRILL_ENABLE_JIT)
      set_tests_properties(linux-raspi5-threads-jit PROPERTIES PROCESSORS 4)
    endif()
  endif()
  # With 32-bit programs: test/linux/build_user32.sh
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux-user32.elf")
    set(user32 ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/run_user32.sh" $<TARGET_FILE:athrill3>)
    add_athrill_test(linux-user32 16 ${user32})
    if(ATHRILL_ENABLE_PARALLEL_CORES)
      add_athrill_test(linux-user32-threads 16 ${user32} threads)
      set_tests_properties(linux-user32-threads PROPERTIES PROCESSORS 4)
      if(ATHRILL_ENABLE_JIT)
        set_tests_properties(linux-user32-threads-jit PROPERTIES PROCESSORS 4)
      endif()
    endif()
  endif()
  # So is the Raspberry Pi Mouse's driver, which build.sh takes as its second argument.
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/build/linux-rtmouse.elf")
    add_athrill_test(linux-rtmouse 16
      ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/linux/run_athrill.sh" $<TARGET_FILE:athrill3> rtmouse)
    # The mouse in a world: docs/testing.md
    set(ATHRILL_RASPIMOUSE_PLUGIN "" CACHE FILEPATH "athrill-device's athrill_raspimouse.so")
    set(ATHRILL_RASPIMOUSE_MANIFEST "" CACHE FILEPATH "The Robot Runtime's manifest of the mouse")
    set(ATHRILL_RASPIMOUSE_SENSORS "" CACHE STRING "Optional: a sensor library and its function (a list)")
    if(ATHRILL_RASPIMOUSE_PLUGIN AND ATHRILL_RASPIMOUSE_MANIFEST)
      foreach(test motors odometry sensors maze)
        add_athrill_test(raspimouse-${test} 16
          ${ARMV8A_TEST_SH} "${CMAKE_CURRENT_SOURCE_DIR}/test/raspimouse/run.sh" ${test} $<TARGET_FILE:athrill3>
            "${ATHRILL_RASPIMOUSE_PLUGIN}" "${ATHRILL_RASPIMOUSE_MANIFEST}" ${ATHRILL_RASPIMOUSE_SENSORS})
        set_tests_properties(raspimouse-${test} PROPERTIES PROCESSORS 3)	# three runs at a time
        if(ATHRILL_ENABLE_JIT)
          set_tests_properties(raspimouse-${test}-jit PROPERTIES PROCESSORS 3)
        endif()
      endforeach()
    endif()
  endif()
endif()
