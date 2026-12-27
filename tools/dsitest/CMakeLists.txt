# dsitest - loads the display and the system for a while and reports what the DSI bridge could not be fed in time.
# Added from the top-level CMakeLists.txt (it shares the dmod of the driver).
set(DMOD_STACK_SIZE 4096)
set(DMOD_DMR_PATH ${CMAKE_CURRENT_SOURCE_DIR}/dsitest.dmr)

dmod_add_executable(dsitest ${DMOD_MODULE_VERSION}
    main.c
)

# dmosi: the tick count; dmdrvi: the graphics ioctls; dmdsi_if: the ioctls of the driver
dmod_link_modules(dsitest
    dmosi
    dmdrvi@>=2.18
)

target_include_directories(dsitest PRIVATE ${CMAKE_SOURCE_DIR}/include)
