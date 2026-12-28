install( DIRECTORY
    complex_hierarchy
    cm5_minima
    ecc83
    interf_u
    jetson-agx-thor-baseboard
    kit-dev-coldfire-xilinx_5213
    microwave
    multichannel
    openair-max
    pic_programmer
    python_scripts_examples
    royalblue54L_feather
    simulation
    "sonde xilinx"
    stickhub
    tiny_tapeout
    video
    vme-wren
    DESTINATION ${KICAD_DEMOS}
    COMPONENT resources
    PATTERN "*.kicad_prl" EXCLUDE PATTERN "*.lck" EXCLUDE PATTERN "*-backups" EXCLUDE
    PATTERN "__pycache__" EXCLUDE
    PATTERN ".pio" EXCLUDE
    PATTERN ".history" EXCLUDE
    )
