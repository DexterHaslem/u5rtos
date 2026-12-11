set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR sparc64)

if(NOT CROSS)
    foreach(prefix sparc64-elf- sparc64-unknown-elf- sparc64-linux-gnu-)
        find_program(CROSS_GCC ${prefix}gcc
            HINTS "${CMAKE_CURRENT_LIST_DIR}/../toolchain/sparc64-elf/bin"
                  C:/cross/sparc64-elf/bin
                  /opt/cross/sparc64-elf/bin
                  /usr/local/cross/sparc64-elf/bin)
        if(CROSS_GCC)
            string(REGEX REPLACE "gcc(\\.exe)?$" "" CROSS "${CROSS_GCC}")
            break()
        endif()
    endforeach()
endif()
if(NOT CROSS)
    message(FATAL_ERROR "No sparc64 gcc found: run tools/build-toolchain.sh "
                        "(tools\\build-toolchain.bat on Windows), or pass -DCROSS=<prefix>")
endif()

# on windows a full compiler path must name the .exe.
if(CMAKE_HOST_WIN32)
    set(EXE .exe)
endif()
set(CMAKE_C_COMPILER ${CROSS}gcc${EXE})
set(CMAKE_ASM_COMPILER ${CROSS}gcc${EXE})
set(CMAKE_OBJCOPY ${CROSS}objcopy${EXE})

# the compiler check must not link: there is no c runtime to link against.
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
