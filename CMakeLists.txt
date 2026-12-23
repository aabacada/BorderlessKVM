cmake_minimum_required(VERSION 3.16)
project(BorderlessKVM VERSION 1.2.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BUILD_TESTS "Build portable unit and loopback integration tests" OFF)

# Core portable library
add_library(borderless_core STATIC
    src/core/crypto.cpp
    src/core/protocol.cpp
    src/core/layout.cpp
    src/core/config.cpp
    src/core/file_transfer.cpp
    src/core/logger.cpp
    src/core/peer_engine.cpp
)
target_include_directories(borderless_core PUBLIC src)

# Network portable library
add_library(borderless_net STATIC
    src/net/socket_util.cpp
    src/net/discovery.cpp
    src/net/mesh_network.cpp
)
target_include_directories(borderless_net PUBLIC src)
target_link_libraries(borderless_net PUBLIC borderless_core)

if(WIN32)
    enable_language(RC)

    set(WIN_DEFS
        _WIN32_WINNT=0x0601
        NTDDI_VERSION=0x06010000
        WINVER=0x0601
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
    )
    target_compile_definitions(borderless_core PUBLIC ${WIN_DEFS})
    target_compile_definitions(borderless_net PUBLIC ${WIN_DEFS})

    if(MINGW)
        add_compile_options(-finput-charset=UTF-8 -Wall -Wextra -Wno-unused-parameter)
        # Ensure Windows 7-compatible static build with zero external runtime DLLs
        set(WIN_EXE_LINK_FLAGS
            -static
            -static-libgcc
            -static-libstdc++
            -mwindows
            -municode
            -Wl,--subsystem,windows:6.01
        )
    elseif(MSVC)
        add_compile_options(/utf-8 /W3 /EHsc)
        set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
        set(WIN_EXE_LINK_FLAGS /SUBSYSTEM:WINDOWS,6.01)
    endif()

    target_link_libraries(borderless_net PUBLIC ws2_32 iphlpapi advapi32)

    add_executable(BorderlessKVM WIN32
        src/win/utf8_util.cpp
        src/win/dpi.cpp
        src/win/input_inject.cpp
        src/win/drag_drop_detect.cpp
        src/win/input_hook.cpp
        src/win/clipboard_win.cpp
        src/win/focus_overlay.cpp
        src/win/ipc_pipe.cpp
        src/win/service_win.cpp
        src/win/worker_host.cpp
        src/win/system_win.cpp
        src/ui/layout_canvas.cpp
        src/ui/tray_icon.cpp
        src/ui/progress_popup.cpp
        src/ui/main_window.cpp
        src/ui/main.cpp
        src/ui/app.rc
    )

    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set_target_properties(BorderlessKVM PROPERTIES OUTPUT_NAME "BorderlessKVM-x64")
    else()
        set_target_properties(BorderlessKVM PROPERTIES OUTPUT_NAME "BorderlessKVM-x86")
    endif()

    target_include_directories(BorderlessKVM PRIVATE src)
    target_compile_definitions(BorderlessKVM PRIVATE ${WIN_DEFS})
    target_link_libraries(BorderlessKVM PRIVATE
        borderless_net
        borderless_core
        ws2_32
        iphlpapi
        comctl32
        comdlg32
        shell32
        ole32
        oleaut32
        uuid
        advapi32
        gdi32
        user32
        shlwapi
    )

    if(MINGW)
        target_link_options(BorderlessKVM PRIVATE ${WIN_EXE_LINK_FLAGS})
    elseif(MSVC)
        target_link_options(BorderlessKVM PRIVATE ${WIN_EXE_LINK_FLAGS})
    endif()

    if(BUILD_TESTS)
        add_executable(borderless_tests
            tests/test_main.cpp
            tests/test_crypto.cpp
            tests/test_protocol.cpp
            tests/test_layout.cpp
            tests/test_file_transfer.cpp
            tests/test_mesh_loopback.cpp
        )
        target_include_directories(borderless_tests PRIVATE src tests)
        target_link_libraries(borderless_tests PRIVATE borderless_net borderless_core ws2_32 iphlpapi advapi32)
        if(MINGW)
            target_link_options(borderless_tests PRIVATE -static -static-libgcc -static-libstdc++)
        endif()
    endif()
else()
    find_package(Threads REQUIRED)
    add_compile_options(-Wall -Wextra -Wno-unused-parameter)
    target_link_libraries(borderless_net PUBLIC Threads::Threads)
    target_link_libraries(borderless_core PUBLIC Threads::Threads)

    if(BUILD_TESTS)
        add_executable(borderless_tests
            tests/test_main.cpp
            tests/test_crypto.cpp
            tests/test_protocol.cpp
            tests/test_layout.cpp
            tests/test_file_transfer.cpp
            tests/test_mesh_loopback.cpp
        )
        target_include_directories(borderless_tests PRIVATE src tests)
        target_link_libraries(borderless_tests PRIVATE borderless_net borderless_core Threads::Threads)
    endif()
endif()
