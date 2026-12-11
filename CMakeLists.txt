# The following lines of boilerplate have to be in your project's
# CMakeLists in this exact order for cmake to work correctly
cmake_minimum_required(VERSION 3.16)

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

project(x16_esp_fw)

# ESP-IDF 5.5.1 crashes in the SPI bus lock interrupt: bg_exit_core() reads
# lock->acquiring_dev twice and the task holding the bus can clear it in
# between (ESP-IDF issue 18527, fixed in a16c003 after 5.5.1). When the IDF
# does not have the fix, build a fixed copy of spi_bus_lock.c instead.
set(_bus_lock "$ENV{IDF_PATH}/components/esp_hw_support/spi_bus_lock.c")
file(READ "${_bus_lock}" _src)
if(NOT _src MATCHES "acquiring_dev = \\(spi_bus_lock_dev_t")
    # the strings have ';' in them, so no CMake lists here
    set(_ok TRUE)
    macro(_bus_lock_fix _old _new)
        string(FIND "${_src}" "${_old}" _at)
        if(_at EQUAL -1)
            set(_ok FALSE)
        endif()
        string(REPLACE "${_old}" "${_new}" _src "${_src}")
    endmacro()
    _bus_lock_fix("    if (lock->acquiring_dev) {"
        "    spi_bus_lock_dev_t *acquiring_dev = (spi_bus_lock_dev_t *)lock->acquiring_dev;\n    if (acquiring_dev) {")
    _bus_lock_fix("if (status & DEV_BG_MASK(lock->acquiring_dev)) {"
        "if (status & DEV_BG_MASK(acquiring_dev)) {")
    _bus_lock_fix("resume_dev_in_isr(lock->acquiring_dev, do_yield);"
        "resume_dev_in_isr(acquiring_dev, do_yield);")
    if(_ok)
        set(_fixed "${CMAKE_BINARY_DIR}/spi_bus_lock_fix/spi_bus_lock.c")
        file(WRITE "${_fixed}" "${_src}")
        idf_component_get_property(_hw_lib esp_hw_support COMPONENT_LIB)
        get_target_property(_srcs ${_hw_lib} SOURCES)
        list(TRANSFORM _srcs REPLACE ".*/spi_bus_lock\\.c$" "${_fixed}")
        set_property(TARGET ${_hw_lib} PROPERTY SOURCES ${_srcs})
        message(STATUS "spi_bus_lock.c: building the fixed copy (ESP-IDF issue 18527)")
    else()
        message(WARNING "spi_bus_lock.c: unknown version, ESP-IDF issue 18527 not fixed")
    endif()
endif()

idf_build_set_property(COMPILE_OPTIONS "-Wno-error=format=" APPEND)
