#
# This program source code file is part of KiCad, a free EDA CAD application.
#
# Copyright (C) 2023 Ian McInerney
#
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public License
# as published by the Free Software Foundation; either version 2
# of the License, or (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program; if not, you may find one here:
# http://www.gnu.org/licenses/old-licenses/gpl-2.0.html
# or you may search the http://www.gnu.org website for the version 2 license,
# or you may write to the Free Software Foundation, Inc.,
# 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA


include_directories( BEFORE ${INC_BEFORE} )

set( INC_AFTER ${INC_AFTER} ${NGSPICE_INCLUDE_DIR} )

# Find out the exact libngspice file name
get_filename_component( NGSPICE_DLL_ABSPATH "${NGSPICE_DLL}" ABSOLUTE )
get_filename_component( NGSPICE_DLL_FILE "${NGSPICE_DLL_ABSPATH}" NAME )

set_property( SOURCE sim/ngspice.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    NGSPICE_DLL_FILE="${NGSPICE_DLL_FILE}"
    )

include_directories(
    ${CMAKE_SOURCE_DIR}
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_SOURCE_DIR}/pcbnew
    ${CMAKE_SOURCE_DIR}/qa/mocks/include
    ${CMAKE_SOURCE_DIR}/qa/qa_utils
    ${CMAKE_SOURCE_DIR}/qa
    ${INC_AFTER}
    )

set( QA_SPICE_SRCS
    # need the mock Pgm for many functions
    ${CMAKE_SOURCE_DIR}/qa/mocks/kicad/common_mocks.cpp

    # The main test entry points
    test_module.cpp

    # Test exporting the netlist
    test_netlist_exporter_spice.cpp

    # Test SPICE library and models
    test_library_spice.cpp
    test_sim_model_inference.cpp
    test_sim_model_ngspice.cpp
    test_sim_model_source_pwl.cpp
    test_sim_regressions.cpp

    # IBIS files
    test_kibis.cpp

    test_ngspice_helpers.cpp
)

if( WIN32 )
    # We want to declare a resource manifest on Windows to enable UTF8 mode
    # Without UTF8 mode, some random IO tests may fail, we set the active code page on normal kicad to UTF8 as well
    if( MINGW )
        # QA_SPICE_RESOURCES variable is set by the macro.
        mingw_resource_compiler( qa_spice )
    else()
        set( QA_SPICE_RESOURCES ${CMAKE_SOURCE_DIR}/resources/msw/qa_spice.rc )
    endif()
endif()

add_executable( qa_spice
    ${QA_SPICE_SRCS}
    ${QA_SPICE_RESOURCES}
)

target_link_libraries( qa_spice
PRIVATE
    eeschema_kiface_objects
    common
    scripting
    kimath
    qa_utils
    qa_schematic_utils
    markdown_lib
    ${NGSPICE_LIBRARY}
    ${GDI_PLUS_LIBRARIES}
    Boost::headers
    Boost::unit_test_framework
)

if( KICAD_SPICE_QA AND MSVC )
    # Allow for MSVC to run from the build directory
    add_custom_command( TARGET qa_spice POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${NGSPICE_DLL}" "$<TARGET_FILE_DIR:qa_spice>"
        )

    add_custom_command( TARGET qa_spice POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${NGSPICE_CM_DIR}" "$<TARGET_FILE_DIR:qa_spice>/ngspice"
        )
endif()


# Eeschema tests, so pretend to be eeschema (for units, etc)
target_compile_definitions( qa_spice
    PUBLIC EESCHEMA
)

kicad_add_boost_test( qa_spice qa_spice )

setup_qa_env( qa_spice )

if( TARGET circuitalive_sim_session )
    # Explicitly requested developer benchmark; never installed or run by ctest.
    add_executable( circuitalive-benchmark-programmable EXCLUDE_FROM_ALL
        benchmark_programmable_runtime.cpp )
    target_link_libraries( circuitalive-benchmark-programmable PRIVATE
        circuitalive_sim_session circuitalive_programmable_runtime )
    target_include_directories( circuitalive-benchmark-programmable PRIVATE
        ${PROJECT_SOURCE_DIR}/eeschema )
    target_include_directories( circuitalive-benchmark-programmable SYSTEM PRIVATE
        ${PROJECT_SOURCE_DIR}/thirdparty/nlohmann_json )
    target_compile_definitions( circuitalive-benchmark-programmable PRIVATE
        CIRCUITALIVE_BENCH_AVR_RUNTIME="${PROJECT_SOURCE_DIR}/simulation/runtime/avr8js.js" )
    add_executable( qa_interactive_sim test_interactive_sim_session.cpp test_interactive_windows_headers.cpp test_interactive_circuit.cpp
        test_interactive_models.cpp test_interactive_measurements.cpp test_interactive_devices.cpp
        test_interactive_complex.cpp test_interactive_power.cpp test_model_design.cpp
        test_interactive_discretes.cpp test_scope_acquisition.cpp test_model_catalog.cpp
        test_analog_model_catalog.cpp test_routing_protection_models.cpp test_register_counter_models.cpp
        test_passive_bridge_relay_models.cpp
        test_jfet_diode_driver_models.cpp test_schmitt_electrical_models.cpp
        test_demo_catalog_models.cpp
        test_standard_symbol_associations.cpp
        test_combinational_logic_models.cpp
        test_small_logic_models.cpp
        test_diode_reverse_bias.cpp
        test_live_controls.cpp test_source_probes.cpp test_digital_pipeline.cpp test_digital_bus.cpp test_memory_resources.cpp test_memory_viewer.cpp test_visual_signals.cpp
        test_programmable_devices.cpp test_esp.cpp test_esp_programming.cpp test_stm32.cpp test_stm32_gdb.cpp test_stm32_usb.cpp test_stm32_ethernet.cpp test_host_bridge.cpp test_arduino_programming.cpp test_simulation_outputs.cpp test_compiled_expressions.cpp test_analog_partition.cpp )
    target_link_libraries( qa_interactive_sim PRIVATE
        circuitalive_interactive circuitalive_sim_session circuitalive_programmable_runtime
        kimath Boost::unit_test_framework )
    target_link_libraries(qa_interactive_sim PRIVATE ZLIB::ZLIB)
    target_include_directories( qa_interactive_sim SYSTEM PRIVATE
        ${PROJECT_SOURCE_DIR}/thirdparty/nlohmann_json )
    target_compile_definitions( qa_interactive_sim PRIVATE
        BOOST_TEST_DYN_LINK
        CIRCUITALIVE_TEST_WORKER="$<TARGET_FILE:circuitalive-sim-worker>"
        CIRCUITALIVE_TEST_AVR_RUNTIME="${PROJECT_SOURCE_DIR}/simulation/runtime/avr8js.js"
        CIRCUITALIVE_TEST_PIC_RUNTIME="${PROJECT_SOURCE_DIR}/simulation/runtime/pic16.js"
        CIRCUITALIVE_TEST_ESP32_LIBRARY="${CIRCUITALIVE_ESP32_QEMU_LIBRARY}"
        CIRCUITALIVE_TEST_STM32_DATA="${PROJECT_SOURCE_DIR}/qa/data/simulation/stm32"
        CIRCUITALIVE_TEST_DEMO="${PROJECT_SOURCE_DIR}/qa/data/simulation/rc_switch_led.cir" )
    add_dependencies( qa_interactive_sim circuitalive-sim-worker )
    if( PYTHON_EXECUTABLE )
        add_test(NAME qa_esp_firmware COMMAND ${PYTHON_EXECUTABLE}
            ${PROJECT_SOURCE_DIR}/qa/tests/cli/test_esp_firmware.py)
        add_test( NAME qa_host_bridge_access COMMAND ${PYTHON_EXECUTABLE}
            ${PROJECT_SOURCE_DIR}/qa/tests/cli/test_host_bridge_access.py
            --worker "$<TARGET_FILE:circuitalive-sim-worker>" )
        set_tests_properties( qa_host_bridge_access PROPERTIES TIMEOUT 120 )
        setup_qa_env( qa_host_bridge_access )
        find_program( CIRCUITALIVE_TEST_GDB NAMES gdb-multiarch arm-none-eabi-gdb gdb )
        if( CIRCUITALIVE_TEST_GDB )
            execute_process( COMMAND "${CIRCUITALIVE_TEST_GDB}" -nx -batch -ex "set architecture arm"
                RESULT_VARIABLE CIRCUITALIVE_GDB_ARM OUTPUT_QUIET ERROR_QUIET TIMEOUT 10 )
            if( CIRCUITALIVE_GDB_ARM EQUAL 0 )
                add_test( NAME qa_stm32_gdb COMMAND ${PYTHON_EXECUTABLE}
                    ${PROJECT_SOURCE_DIR}/qa/tests/cli/test_stm32_gdb.py
                    --worker "$<TARGET_FILE:circuitalive-sim-worker>" --gdb "${CIRCUITALIVE_TEST_GDB}" )
                set_tests_properties( qa_stm32_gdb PROPERTIES TIMEOUT 120 )
                setup_qa_env( qa_stm32_gdb )
            endif()
        endif()
    endif()
    # Optional developer checks; Node is never an installed runtime dependency.
    find_program( CIRCUITALIVE_TEST_NODE NAMES node nodejs )
    if( CIRCUITALIVE_TEST_NODE )
        foreach( check IN ITEMS simulation_devices mcu_serial avr_serial avr_peripherals avr_decoder avr_timing esp_runtime stm32 stm32_debug stm32_extended stm32_peripherals stm32_io stm32_usb stm32_ethernet stm32_scheduler cortex_m_fpu )
            add_test( NAME qa_${check} COMMAND ${CIRCUITALIVE_TEST_NODE}
                ${PROJECT_SOURCE_DIR}/qa/tests/cli/test_${check}.cjs )
            set_tests_properties( qa_${check} PROPERTIES TIMEOUT 120 )
        endforeach()
    endif()
    add_executable( qa_memory_viewer test_memory_viewer_gui.cpp
        ${PROJECT_SOURCE_DIR}/eeschema/circuitalive/memory_viewer.cpp )
    target_link_libraries( qa_memory_viewer PRIVATE circuitalive_interactive
        circuitalive_sim_session circuitalive_programmable_runtime
        Boost::unit_test_framework ${wxWidgets_LIBRARIES} )
    target_compile_definitions( qa_memory_viewer PRIVATE BOOST_TEST_DYN_LINK
        BOOST_TEST_ALTERNATIVE_INIT_API CIRCUITALIVE_TEST_WORKER="$<TARGET_FILE:circuitalive-sim-worker>" )
    add_dependencies( qa_memory_viewer circuitalive-sim-worker )
    kicad_add_boost_test( qa_memory_viewer qa_memory_viewer )
    setup_qa_env( qa_memory_viewer )
    add_executable( qa_host_access_gui test_host_access_gui.cpp
        test_examples_gui.cpp test_arduino_setup_gui.cpp
        ${PROJECT_SOURCE_DIR}/eeschema/circuitalive/arduino_setup_dialog.cpp
        ${PROJECT_SOURCE_DIR}/eeschema/circuitalive/host_access_dialog.cpp
        ${PROJECT_SOURCE_DIR}/qa/mocks/kicad/common_mocks.cpp )
    if( WIN32 )
        target_sources( qa_host_access_gui PRIVATE ${PROJECT_SOURCE_DIR}/resources/msw/qa_spice.rc )
    endif()
    target_include_directories( qa_host_access_gui SYSTEM PRIVATE ${PROJECT_SOURCE_DIR}/thirdparty/nlohmann_json )
    if( MSVC )
        target_link_libraries( qa_host_access_gui PRIVATE circuitalive_interactive_gui )
    else()
        target_link_libraries( qa_host_access_gui PRIVATE circuitalive_interactive )
    endif()
    target_link_libraries( qa_host_access_gui PRIVATE
        kicommon qa_utils Boost::unit_test_framework ${wxWidgets_LIBRARIES} )
    target_compile_definitions( qa_host_access_gui PRIVATE BOOST_TEST_DYN_LINK BOOST_TEST_ALTERNATIVE_INIT_API
        CIRCUITALIVE_TEST_EXAMPLES="${PROJECT_SOURCE_DIR}/demos/simulation/New-Feature" )
    kicad_add_boost_test( qa_host_access_gui qa_host_access_gui )
    add_dependencies( qa_host_access_gui circuitalive-arduino-discovery )
    setup_qa_env( qa_host_access_gui )
    # The ordinary SPICE fixture uses wxAppConsole; real model dialogs require
    # GTK/wxApp initialization and a display, so keep this test in a GUI runner.
    add_executable( qa_arduino_model_gui test_arduino_model_gui.cpp
        ${PROJECT_SOURCE_DIR}/qa/mocks/kicad/common_mocks.cpp )
    target_link_libraries( qa_arduino_model_gui PRIVATE eeschema_kiface_objects common scripting kimath
        qa_utils qa_schematic_utils markdown_lib ${NGSPICE_LIBRARY} ${GDI_PLUS_LIBRARIES}
        Boost::headers Boost::unit_test_framework )
    target_compile_definitions( qa_arduino_model_gui PRIVATE BOOST_TEST_DYN_LINK BOOST_TEST_ALTERNATIVE_INIT_API
        CIRCUITALIVE_TEST_EXAMPLES="${PROJECT_SOURCE_DIR}/demos/simulation/New-Feature" )
    kicad_add_boost_test( qa_arduino_model_gui qa_arduino_model_gui )
    setup_qa_env( qa_arduino_model_gui )
    add_test( NAME qa_interactive_sim COMMAND qa_interactive_sim --log_level=test_suite )
    # Full catalog sweeps launch thousands of isolated workers. Windows runners
    # exceed ten minutes even while every case continues to make progress.
    set_tests_properties( qa_interactive_sim PROPERTIES TIMEOUT 1800 )
    # Exercise the desktop JSON imports as well as the standalone worker build.
    # A static-only test cannot expose collisions with kicommon's import library.
    add_executable( qa_circuitalive_json_link test_circuitalive_json_link.cpp )
    if( MSVC )
        target_link_libraries( qa_circuitalive_json_link PRIVATE circuitalive_interactive_gui kicommon )
    else()
        target_link_libraries( qa_circuitalive_json_link PRIVATE circuitalive_interactive kicommon )
    endif()
    target_compile_definitions( qa_circuitalive_json_link PRIVATE
        CIRCUITALIVE_TEST_WORKER="$<TARGET_FILE:circuitalive-sim-worker>"
        CIRCUITALIVE_JSON_LINK_MODEL="${PROJECT_SOURCE_DIR}/simulation/models/resistor.casim" )
    add_dependencies( qa_circuitalive_json_link circuitalive-sim-worker )
    add_test( NAME qa_circuitalive_json_link COMMAND qa_circuitalive_json_link )
    set_tests_properties( qa_circuitalive_json_link PROPERTIES TIMEOUT 30 )
    target_sources( qa_spice PRIVATE test_interactive_schematic.cpp test_example_projects.cpp )
    target_compile_definitions( qa_spice PRIVATE
        CIRCUITALIVE_TEST_WORKER="$<TARGET_FILE:circuitalive-sim-worker>"
        CIRCUITALIVE_TEST_EXAMPLES="${PROJECT_SOURCE_DIR}/demos/simulation/New-Feature" )
    add_dependencies( qa_spice circuitalive-sim-worker )
endif()
