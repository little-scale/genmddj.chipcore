cmake_minimum_required(VERSION 3.16)
project(genmddj_chipcore VERSION 0.1.0 LANGUAGES C)

# Embedding the library must not turn on tests or examples in the host.
set(chipcore_top OFF)
if(CMAKE_CURRENT_SOURCE_DIR STREQUAL CMAKE_SOURCE_DIR)
    set(chipcore_top ON)
endif()
option(CHIPCORE_TESTS "Build the chip tests" ${chipcore_top})
option(CHIPCORE_EXAMPLES "Build the WAV examples" ${chipcore_top})

add_library(genmddj_chipcore STATIC src/ym2612.c src/sn76489.c)
add_library(genmddj::chipcore ALIAS genmddj_chipcore)
set_target_properties(genmddj_chipcore PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_EXTENSIONS OFF
    EXPORT_NAME chipcore)
target_compile_features(genmddj_chipcore PRIVATE c_std_99)
target_include_directories(genmddj_chipcore PUBLIC
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)

if(CHIPCORE_TESTS)
    enable_testing()
endif()
foreach(chip IN ITEMS ym2612 sn76489)
    if(CHIPCORE_TESTS)
        add_executable(test_${chip} tests/test_${chip}.c)
        target_link_libraries(test_${chip} PRIVATE genmddj::chipcore)
        add_test(NAME ${chip} COMMAND test_${chip})
    endif()
    if(CHIPCORE_EXAMPLES)
        add_executable(play_${chip} examples/${chip}.c)
        target_link_libraries(play_${chip} PRIVATE genmddj::chipcore)
        if(CHIPCORE_TESTS)
            add_test(NAME render_${chip}
                COMMAND ${CMAKE_COMMAND} "-DPROGRAM=$<TARGET_FILE:play_${chip}>"
                        -DCHIP=${chip} -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/check_wav.cmake")
        endif()
    endif()
endforeach()

if(chipcore_top)
    include(GNUInstallDirs)
    include(CMakePackageConfigHelpers)
    set(pkgdir "${CMAKE_INSTALL_LIBDIR}/cmake/genmddj_chipcore")
    write_basic_package_version_file(
        "${CMAKE_CURRENT_BINARY_DIR}/genmddj_chipcoreConfigVersion.cmake"
        COMPATIBILITY SameMinorVersion)
    install(TARGETS genmddj_chipcore EXPORT chipcoreTargets
            ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/gmdj DESTINATION include)
    install(EXPORT chipcoreTargets NAMESPACE genmddj::
            FILE genmddj_chipcoreConfig.cmake DESTINATION ${pkgdir})
    install(FILES "${CMAKE_CURRENT_BINARY_DIR}/genmddj_chipcoreConfigVersion.cmake"
            DESTINATION ${pkgdir})
    install(FILES LICENSE DESTINATION ${CMAKE_INSTALL_DATADIR}/genmddj_chipcore)
endif()
