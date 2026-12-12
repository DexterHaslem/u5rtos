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

# install payload: a ustar archive of userland/data/* (later also the program
# elfs), linked into the image by src/payload.S. see docs/usermode-plan.md
find_package(Python3 COMPONENTS Interpreter)
file(GLOB U5_PAYLOAD_FILES CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/userland/data/*)
if(Python3_FOUND)
    set(PAYLOAD_TAR ${CMAKE_CURRENT_BINARY_DIR}/payload.tar)
    add_custom_command(OUTPUT ${PAYLOAD_TAR}
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkpayload.py
                -o ${PAYLOAD_TAR} ${U5_PAYLOAD_FILES}
        DEPENDS ${U5_PAYLOAD_FILES} ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkpayload.py
        VERBATIM)
    set_source_files_properties(src/payload.S PROPERTIES
        COMPILE_DEFINITIONS U5_PAYLOAD
        COMPILE_OPTIONS "-Wa,-I${CMAKE_CURRENT_BINARY_DIR}"
        OBJECT_DEPENDS ${PAYLOAD_TAR})
else()
    message(STATUS "no python 3: kernel built without an install payload")
endif()

# stripped copy for tftp: boot net:<server>,kernel.net,<client>
# copied to TFTP_DIR after each build if that folder exists; empty turns it off
if(CMAKE_HOST_WIN32)
    set(TFTP_DIR_DEFAULT "P:/tftp")
else()
    set(TFTP_DIR_DEFAULT "/srv/samba/public/tftp")
endif()
set(TFTP_DIR "${TFTP_DIR_DEFAULT}" CACHE PATH "TFTP folder kernel.net is copied to after a build")
add_custom_command(TARGET kernel POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} -S $<TARGET_FILE:kernel> ${CMAKE_CURRENT_BINARY_DIR}/kernel.net
    VERBATIM)

# every build, not only when the kernel relinks; copies only if it changed
add_custom_target(tftp ALL
    COMMAND ${CMAKE_COMMAND} -DSRC=${CMAKE_CURRENT_BINARY_DIR}/kernel.net -DDST=${TFTP_DIR}
            -P ${CMAKE_CURRENT_SOURCE_DIR}/tools/tftp-copy.cmake
    DEPENDS kernel VERBATIM)

# disk boot block, loaded by obp from sectors 1-15 (see tools/mkdisk.py)
add_executable(bootblk boot/bootblk.c)
set_target_properties(bootblk PROPERTIES SUFFIX .elf)
target_compile_options(bootblk PRIVATE
    ${C_STD} -m64 -mcpu=ultrasparc -mcmodel=medlow -mno-fpu
    -ffreestanding -fno-pic -fno-pie -fno-stack-protector
    -fno-tree-loop-distribute-patterns -fno-asynchronous-unwind-tables
    -Os -Wall -Wextra -Wno-unused-parameter)
target_link_options(bootblk PRIVATE
    -nostdlib -static -no-pie -Wl,--build-id=none -Wl,--no-warn-rwx-segments
    -T ${CMAKE_CURRENT_SOURCE_DIR}/boot/bootblk.ld)
set_property(TARGET bootblk APPEND PROPERTY LINK_DEPENDS
    ${CMAKE_CURRENT_SOURCE_DIR}/boot/bootblk.ld)

# raw image for dd to a disk or sd card: boot disk ide=poll
if(Python3_FOUND)
    set(DISK_IMG ${CMAKE_CURRENT_BINARY_DIR}/disk.img)
    add_custom_command(OUTPUT ${DISK_IMG}
        COMMAND Python3::Interpreter ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkdisk.py
                -b $<TARGET_FILE:bootblk> -o ${DISK_IMG} $<TARGET_FILE:kernel>
        DEPENDS kernel bootblk ${CMAKE_CURRENT_SOURCE_DIR}/tools/mkdisk.py
        VERBATIM)
    add_custom_target(disk ALL DEPENDS ${DISK_IMG})
else()
    message(STATUS "no python 3: disk.img won't be built")
endif()

find_program(QEMU qemu-system-sparc64
    HINTS "C:/Program Files/qemu" /opt/homebrew/bin /usr/local/bin)

set(U5_DISKS "" CACHE STRING "Raw disk images attached as IDE hda..hdd (;-separated)")
set(QEMU_DISK_ARGS)
set(disk_index 0)
foreach(disk IN LISTS U5_DISKS)
    if(disk_index GREATER 3)
        message(FATAL_ERROR "U5_DISKS: at most four disks")
    endif()
    get_filename_component(disk "${disk}" ABSOLUTE)
    list(APPEND QEMU_DISK_ARGS -drive "file=${disk},format=raw,if=ide,index=${disk_index}")
    math(EXPR disk_index "${disk_index} + 1")
endforeach()

add_custom_target(run
    COMMAND "${QEMU}" -M sun4u -m 256 -nographic -no-reboot
            -kernel $<TARGET_FILE:kernel> ${QEMU_DISK_ARGS}
    DEPENDS kernel USES_TERMINAL VERBATIM)

add_custom_target(run-gfx
    COMMAND "${QEMU}" -M sun4u -m 256 -g 1152x900x32 -serial stdio -no-reboot
            -kernel $<TARGET_FILE:kernel> ${QEMU_DISK_ARGS}
    DEPENDS kernel USES_TERMINAL VERBATIM)

add_custom_target(debug
    COMMAND "${QEMU}" -M sun4u -m 256 -nographic -no-reboot
            -serial telnet:127.0.0.1:4444,server=on,wait=off
            -kernel $<TARGET_FILE:kernel> ${QEMU_DISK_ARGS} -s -S
    DEPENDS kernel USES_TERMINAL VERBATIM)

if(Python3_FOUND)
    add_custom_target(run-disk
        COMMAND "${QEMU}" -M sun4u -m 256 -nographic -no-reboot
                -drive file=${DISK_IMG},format=raw,if=ide,index=0 -boot c
        DEPENDS disk USES_TERMINAL VERBATIM)
endif()
