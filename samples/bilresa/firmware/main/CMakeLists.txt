idf_component_register(SRCS "parent.c" "controller.c"
    REQUIRES openthread nvs_flash esp_event esp_timer esp_driver_usb_serial_jtag vfs mbedtls)

if(NOT CMAKE_BUILD_EARLY_EXPANSION)
    set(matter_dir "${CMAKE_CURRENT_LIST_DIR}/../matter")
    set(target riscv32imac-unknown-none-elf)
    set(out "${CMAKE_BINARY_DIR}/cargo")
    set(archive "${out}/${target}/release/libbilresa_matter.a")
    add_custom_command(OUTPUT "${archive}"
        COMMAND cargo build --release --locked --target ${target} --target-dir "${out}"
        WORKING_DIRECTORY "${matter_dir}"
        DEPENDS "${matter_dir}/Cargo.toml" "${matter_dir}/Cargo.lock"
            "${matter_dir}/src/lib.rs" "${matter_dir}/src/runtime.rs" "${matter_dir}/src/subscription.rs"
        VERBATIM)
    add_custom_target(bilresa_rust DEPENDS "${archive}")
    add_prebuilt_library(bilresa_matter "${archive}")
    add_dependencies(bilresa_matter bilresa_rust)
    target_link_libraries(${COMPONENT_LIB} PRIVATE bilresa_matter)
endif()
