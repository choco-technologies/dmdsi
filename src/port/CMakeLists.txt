# ======================================================================
#               dmdsi_port Module Configuration
# ======================================================================

# Name of the module
set(DMOD_MODULE_NAME        dmdsi_port)

# Version is already set above and used in project()

# Author (should be string)
set(DMOD_AUTHOR_NAME        "Patryk Kubiak")

# Stack size for the module (should be integer)
set(DMOD_STACK_SIZE         1024)

# Path to the DMR file for this module
set(DMOD_DMR_PATH           ${CMAKE_SOURCE_DIR}/dmdsi_port.dmr)

#
#   dmod_add_library - create a library module
#   it has the same signature as add_library
#   and can be used in the same way after the creation
#   (for example, to link libraries)
#
dmod_add_library(${DMOD_MODULE_NAME} ${DMOD_MODULE_VERSION}
    # List of source files - can include C and C++ files
    ${DMOD_CPU_FAMILY}/port.c
)

# dmdrvi: headers only (the types of dmdsi_types.h)
dmod_link_modules(${DMOD_MODULE_NAME}
    dmdrvi@>=2.18
)

target_include_directories(${DMOD_MODULE_NAME} BEFORE PRIVATE
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
)

# The register and ll headers of ESP-IDF 6.1 that the port is written against (esp32p4/idf/README.md)
if(DMOD_CPU_FAMILY STREQUAL "esp32p4")
    target_include_directories(${DMOD_MODULE_NAME} PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/esp32p4/idf ${CMAKE_CURRENT_SOURCE_DIR}/esp32p4/idf/esp32p4)
    target_compile_options(${DMOD_MODULE_NAME} PRIVATE -std=gnu11)   # (the headers of ESP-IDF use typeof and asm)
endif()

target_include_directories(${DMOD_MODULE_NAME}_if INTERFACE
    ${CMAKE_SOURCE_DIR}/include
)
