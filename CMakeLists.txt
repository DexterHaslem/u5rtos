cmake_minimum_required(VERSION 3.20)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "Build out of source: cmake -S . -B build -G Ninja")
endif()

if(NOT CMAKE_TOOLCHAIN_FILE)
    set(CMAKE_TOOLCHAIN_FILE "${CMAKE_CURRENT_SOURCE_DIR}/cmake/toolchain.cmake")
endif()

project(u5 C ASM)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

file(GLOB KERNEL_SOURCES CONFIGURE_DEPENDS src/*.c src/*.S)
add_executable(kernel ${KERNEL_SOURCES})
set_target_properties(kernel PROPERTIES SUFFIX .elf)

# gcc 14+ knows -std=c23; gcc 13 calls it c2x.
include(CheckCCompilerFlag)
check_c_compiler_flag(-std=c23 HAVE_STD_C23)
if(HAVE_STD_C23)
    set(C_STD -std=c23)
else()
    set(C_STD -std=c2x)
endif()

target_include_directories(kernel PRIVATE src)

# medlow: the image is below 4GB. No FPU (PSTATE.PEF stays off). The app
# registers %g2-%g4 are left to the trap code. ultrasparc: v9a, for the
# %tick_cmpr / %softint names.
target_compile_options(kernel PRIVATE
    $<$<COMPILE_LANGUAGE:C>:${C_STD}>
    -m64 -mcpu=ultrasparc -mcmodel=medlow -mno-fpu -mno-app-regs
    -ffreestanding -fno-pic -fno-pie -fno-stack-protector
    -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables
    -O2 -g
    $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra -Wstrict-prototypes
                            -Wmissing-prototypes -Wno-unused-parameter>)

target_link_options(kernel PRIVATE
    -nostdlib -static -no-pie -Wl,--build-id=none -Wl,-n -Wl,--no-warn-rwx-segments -Wl,-z,noexecstack
    -T ${CMAKE_CURRENT_SOURCE_DIR}/link.ld)
target_link_libraries(kernel PRIVATE gcc)
set_property(TARGET kernel APPEND PROPERTY LINK_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/link.ld)

find_program(QEMU qemu-system-sparc64 HINTS "C:/Program Files/qemu")

# OpenBIOS loads and starts an ELF given with -kernel.
add_custom_target(run
    COMMAND "${QEMU}" -M sun4u -m 256 -nographic -no-reboot
            -kernel $<TARGET_FILE:kernel>
    DEPENDS kernel USES_TERMINAL VERBATIM)

add_custom_target(debug
    COMMAND "${QEMU}" -M sun4u -m 256 -nographic -no-reboot
            -serial telnet:127.0.0.1:4444,server=on,wait=off
            -kernel $<TARGET_FILE:kernel> -s -S
    DEPENDS kernel USES_TERMINAL VERBATIM)
