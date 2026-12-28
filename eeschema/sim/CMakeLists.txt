# Isolated solver process on Linux and Windows.
if( CMAKE_SYSTEM_NAME STREQUAL "Linux" OR WIN32 )
    find_package( Threads REQUIRED )
    find_package( ZLIB REQUIRED )
    add_subdirectory( ${PROJECT_SOURCE_DIR}/thirdparty/quickjs-ng
        ${CMAKE_CURRENT_BINARY_DIR}/quickjs-ng )
    add_library( circuitalive_programmable_runtime STATIC programmable_runtime.cpp avr_accelerator.cpp cortex_accelerator.cpp esp_accelerator.cpp esp_process.cpp esp_virtual_network.cpp compiled_expression.cpp programmable_pipeline.cpp )
    set_target_properties( circuitalive_programmable_runtime PROPERTIES POSITION_INDEPENDENT_CODE ON )
    if( CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang" )
        target_compile_options( circuitalive_programmable_runtime PRIVATE
            $<$<OR:$<CONFIG:Release>,$<CONFIG:RelWithDebInfo>>:-O3> )
    endif()
    target_include_directories( circuitalive_programmable_runtime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} )
    target_include_directories( circuitalive_programmable_runtime SYSTEM PRIVATE
        ${PROJECT_SOURCE_DIR}/thirdparty/nlohmann_json )
    target_link_libraries( circuitalive_programmable_runtime PRIVATE circuitalive_quickjs Threads::Threads )
    set(CIRCUITALIVE_ESP32_QEMU_LIBRARY "${PROJECT_SOURCE_DIR}/.circuitalive/esp32/lib/libqemu-xtensa${CMAKE_SHARED_LIBRARY_SUFFIX}" CACHE FILEPATH "CircuitAlive patched PICSimLab QEMU library")
    add_library(circuitalive_esp8266 STATIC
        ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/src/cpu.c
        ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/src/soc.c
        ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/src/rom.c
        ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/src/crypto.c
        ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/src/net.c
        ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/src/chip_profile.c)
    target_include_directories(circuitalive_esp8266 PUBLIC ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/src)
    # CircuitAlive adds a portable switch dispatch for MSVC.
    set_target_properties(circuitalive_esp8266 PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
    option(CIRCUITALIVE_PORTABLE_XTENSA "Use portable LX106 dispatch (also used by MSVC)" OFF)
    if(MSVC OR CIRCUITALIVE_PORTABLE_XTENSA)
        target_compile_definitions(circuitalive_esp8266 PRIVATE CIRCUITALIVE_PORTABLE_XTENSA=1)
    endif()
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(circuitalive_esp8266 PRIVATE -O3 -Wno-sign-compare -Wno-unused-parameter)
    endif()
    add_executable(circuitalive-esp-worker esp_worker.cpp esp_8266_engine.cpp esp_8266_profile.cpp esp_32_engine.cpp platform_runtime.cpp)
    target_include_directories(circuitalive-esp-worker SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/thirdparty/nlohmann_json)
    target_link_libraries(circuitalive-esp-worker PRIVATE circuitalive_esp8266 ${CMAKE_DL_LIBS} Threads::Threads)
    if(WIN32)
        target_link_libraries(circuitalive-esp-worker PRIVATE ws2_32 psapi)
    endif()
    target_compile_definitions(circuitalive-esp-worker PRIVATE CIRCUITALIVE_ESP32_QEMU_LIBRARY="${CIRCUITALIVE_ESP32_QEMU_LIBRARY}")
    target_compile_definitions(circuitalive_programmable_runtime PRIVATE CIRCUITALIVE_ESP_WORKER_PATH="$<TARGET_FILE:circuitalive-esp-worker>")
    add_dependencies(circuitalive_programmable_runtime circuitalive-esp-worker)
    install(TARGETS circuitalive-esp-worker RUNTIME DESTINATION ${KICAD_BIN})
    install(FILES ${PROJECT_SOURCE_DIR}/tools/circuitalive/prepare_esp_firmware.py
        ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/scripts/network_profile.py
        DESTINATION share/circuitalive/tools)
    install(FILES ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/LICENSE ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-emulator/NOTICE.md DESTINATION share/circuitalive/licenses/esp8266-emulator)
    install(FILES ${PROJECT_SOURCE_DIR}/thirdparty/esp8266-sdk-signatures/NOTICE.md DESTINATION share/circuitalive/licenses/esp8266-sdk-signatures)
    if(EXISTS "${CIRCUITALIVE_ESP32_QEMU_LIBRARY}")
        get_filename_component(CIRCUITALIVE_ESP32_BACKEND_ROOT "${CIRCUITALIVE_ESP32_QEMU_LIBRARY}" DIRECTORY)
        get_filename_component(CIRCUITALIVE_ESP32_BACKEND_ROOT "${CIRCUITALIVE_ESP32_BACKEND_ROOT}" DIRECTORY)
        install(FILES "${CIRCUITALIVE_ESP32_QEMU_LIBRARY}" DESTINATION lib/circuitalive/esp32)
        if(WIN32)
            install(DIRECTORY "${CIRCUITALIVE_ESP32_BACKEND_ROOT}/lib/" DESTINATION lib/circuitalive/esp32 FILES_MATCHING PATTERN "*.dll")
        endif()
        install(DIRECTORY "${CIRCUITALIVE_ESP32_BACKEND_ROOT}/share/" DESTINATION share/circuitalive/esp32 OPTIONAL)
        install(DIRECTORY "${CIRCUITALIVE_ESP32_BACKEND_ROOT}/licenses/" DESTINATION share/circuitalive/licenses/esp32-qemu OPTIONAL)
        install(FILES "${CIRCUITALIVE_ESP32_BACKEND_ROOT}/manifest.json" DESTINATION share/circuitalive/esp32 OPTIONAL)
        install(DIRECTORY "${CIRCUITALIVE_ESP32_BACKEND_ROOT}/source/" DESTINATION share/circuitalive/sources/esp32-qemu OPTIONAL)
    endif()
    set( CIRCUITALIVE_SIM_SESSION_SOURCES
        interactive_sim_session.cpp memory_image.cpp esp_firmware.cpp esp_8266_profile.cpp runtime_memory.cpp platform_runtime.cpp
        host_bridge.cpp host_bridge_usbip.cpp host_bridge_network.cpp host_bridge_access.cpp host_at_modem.cpp host_bridge_uart.cpp
        arduino_programmer.cpp arduino_firmware.cpp arduino_registry.cpp host_bridge_arduino.cpp
        esp_programmer.cpp host_bridge_esp.cpp
        host_bridge_gdb.cpp gdb_remote.cpp )
    function( circuitalive_add_session_library target )
        add_library( ${target} STATIC ${CIRCUITALIVE_SIM_SESSION_SOURCES} )
        target_include_directories( ${target} PUBLIC ${CMAKE_CURRENT_SOURCE_DIR} )
        target_include_directories( ${target} SYSTEM PRIVATE
            ${PROJECT_SOURCE_DIR}/thirdparty/nlohmann_json )
        target_link_libraries( ${target} PRIVATE Threads::Threads ${CMAKE_DL_LIBS} ZLIB::ZLIB )
        if( WIN32 )
            target_link_libraries( ${target} PRIVATE psapi ws2_32 advapi32 )
        endif()
    endfunction()
    circuitalive_add_session_library( circuitalive_sim_session )
    add_executable( circuitalive-arduino-discovery arduino_discovery.cpp arduino_monitor.cpp esp_monitor.cpp )
    target_include_directories( circuitalive-arduino-discovery SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/thirdparty/nlohmann_json )
    target_link_libraries( circuitalive-arduino-discovery PRIVATE circuitalive_sim_session )
    install( TARGETS circuitalive-arduino-discovery RUNTIME DESTINATION ${KICAD_BIN} )
    install( DIRECTORY ${PROJECT_SOURCE_DIR}/simulation/arduino/avr/
             DESTINATION share/circuitalive/arduino/avr )
    install( FILES ${PROJECT_SOURCE_DIR}/simulation/arduino/README.md
             DESTINATION share/circuitalive/arduino )
    if( MSVC )
        # kicommon exports nlohmann::json through JSON_COMMON_EXPORT_STUB.
        # Desktop objects must see its dllimport before instantiating JSON.
        # Keep the original library independent for the isolated worker/tests.
        circuitalive_add_session_library( circuitalive_sim_session_gui )
        target_include_directories( circuitalive_sim_session_gui PUBLIC ${PROJECT_SOURCE_DIR}/include )
        target_compile_options( circuitalive_sim_session_gui PUBLIC /FIjson_common.h )
        target_link_libraries( circuitalive_sim_session_gui PRIVATE kicommon )
    endif()

    add_library( circuitalive-memory MODULE memory_cm/ifspec.c memory_cm/cfunc.c memory_cm/module.c
        memory_cm/programmable_pin.c memory_cm/programmable_pin_ifspec.c
        memory_cm/expression.c memory_cm/expression_ifspec.c
        ${PROJECT_SOURCE_DIR}/thirdparty/ngspice-xspice/dstring.c )
    set_target_properties( circuitalive-memory PROPERTIES PREFIX "" SUFFIX ".cm" )
    set_target_properties( circuitalive-memory PROPERTIES WINDOWS_EXPORT_ALL_SYMBOLS ON )
    target_compile_features( circuitalive-memory PRIVATE c_std_11 )
    if( MSVC )
        # Use the port's internal headers and Visual C++ config, completing
        # the private RFSPICE header omitted by its install rules.
        # Its ngspice 46 ABI differs from the bundled ngspice 47/MSYS2 headers.
        include( "${PROJECT_SOURCE_DIR}/cmake/CircuitAliveNgspiceHeaders.cmake" )
        circuitalive_ngspice_msvc_includes( "${NGSPICE_INCLUDE_DIR}" CA_NGSPICE_CM_INCLUDE )
    else()
        set( CA_NGSPICE_CM_INCLUDE "${PROJECT_SOURCE_DIR}/thirdparty/ngspice-xspice/include" )
        include( CheckLibraryExists )
        # Replacing the library at the same path must invalidate ABI probes too.
        file( SHA256 "${NGSPICE_LIBRARY}" CA_NGSPICE_LIBRARY_DIGEST )
        if( NOT CA_NGSPICE_LIBRARY_DIGEST STREQUAL CA_NGSPICE_ABI_DIGEST )
            foreach( feature KLU CIDER PREDICTOR BUNDLED_KLU BUNDLED_CIDER BUNDLED_PREDICTOR )
                unset( CA_NGSPICE_${feature} CACHE )
            endforeach()
            set( CA_NGSPICE_ABI_DIGEST "${CA_NGSPICE_LIBRARY_DIGEST}" CACHE INTERNAL "Probed ngspice binary" )
        endif()
        check_library_exists( "${NGSPICE_LIBRARY}" MIFbindCSC "" CA_NGSPICE_KLU )
        check_library_exists( "${NGSPICE_LIBRARY}" NUMDinfo "" CA_NGSPICE_CIDER )
        check_library_exists( "${NGSPICE_LIBRARY}" NIpred "" CA_NGSPICE_PREDICTOR )
        # The patched Linux shared build hides upstream private symbols.
        # Its explicit markers expose the same CKT layout capabilities.
        check_library_exists( "${NGSPICE_LIBRARY}" CircuitAliveNgspiceKLU "" CA_NGSPICE_BUNDLED_KLU )
        check_library_exists( "${NGSPICE_LIBRARY}" CircuitAliveNgspiceCIDER "" CA_NGSPICE_BUNDLED_CIDER )
        check_library_exists( "${NGSPICE_LIBRARY}" CircuitAliveNgspicePREDICTOR "" CA_NGSPICE_BUNDLED_PREDICTOR )
        if( CA_NGSPICE_KLU OR CA_NGSPICE_BUNDLED_KLU )
            target_compile_definitions( circuitalive-memory PRIVATE KLU )
        endif()
        if( CA_NGSPICE_CIDER OR CA_NGSPICE_BUNDLED_CIDER )
            target_compile_definitions( circuitalive-memory PRIVATE CIDER )
        endif()
        if( CA_NGSPICE_PREDICTOR OR CA_NGSPICE_BUNDLED_PREDICTOR )
            target_compile_definitions( circuitalive-memory PRIVATE PREDICTOR )
        endif()
    endif()
    target_include_directories( circuitalive-memory SYSTEM PRIVATE ${CA_NGSPICE_CM_INCLUDE} )
    include( CMakePushCheckState )
    include( CheckStructHasMember )
    cmake_push_check_state( RESET )
    set( CMAKE_REQUIRED_INCLUDES "${CA_NGSPICE_CM_INCLUDE}" )
    check_struct_has_member( "struct coreInfo_t" dllitf_MIFnoise
        "ngspice/config.h;ngspice/ngspice.h;ngspice/dllitf.h" CA_NGSPICE_HAS_NOISE LANGUAGE C )
    cmake_pop_check_state()
    if( CA_NGSPICE_HAS_NOISE )
        target_compile_definitions( circuitalive-memory PRIVATE CA_NGSPICE_HAS_NOISE )
    endif()
    target_link_libraries( circuitalive-memory PRIVATE ${NGSPICE_LIBRARY} )
    install( TARGETS circuitalive-memory LIBRARY DESTINATION ${KICAD_BIN} )
    add_executable( circuitalive-sim-worker interactive_sim_worker.cpp )
    target_include_directories( circuitalive-sim-worker SYSTEM PRIVATE
        ${PROJECT_SOURCE_DIR}/thirdparty/nlohmann_json ${NGSPICE_INCLUDE_DIR} )
    target_link_libraries( circuitalive-sim-worker PRIVATE ${NGSPICE_LIBRARY} Threads::Threads circuitalive_sim_session circuitalive_programmable_runtime ${CMAKE_DL_LIBS} )
    add_dependencies( circuitalive-sim-worker circuitalive-memory )
    install( TARGETS circuitalive-sim-worker RUNTIME DESTINATION ${KICAD_BIN} )
    # Optional user-mode Ethernet network. Loaded through the public libslirp
    # ABI; installations without it retain UART/USB/TAP and report its absence.
    if( CMAKE_SYSTEM_NAME STREQUAL "Linux" )
        find_library( CIRCUITALIVE_SLIRP_LIBRARY NAMES slirp libslirp.so.0 )
        if( CIRCUITALIVE_SLIRP_LIBRARY )
            get_filename_component( CIRCUITALIVE_SLIRP_REALPATH ${CIRCUITALIVE_SLIRP_LIBRARY} REALPATH )
            install( FILES ${CIRCUITALIVE_SLIRP_REALPATH} DESTINATION ${KICAD_LIB} RENAME libslirp.so.0 )
        endif()
    endif()
endif()
