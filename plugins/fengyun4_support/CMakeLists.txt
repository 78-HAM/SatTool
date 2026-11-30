cmake_minimum_required(VERSION 3.12)
project(fengyun4_support)


file(GLOB_RECURSE fengyun4_support_CPPS *.cpp openjp2/*.c)
add_library(fengyun4_support SHARED ${fengyun4_support_CPPS} fy4/jpeg_resync.c)
target_link_libraries(fengyun4_support PUBLIC satdump_core)
target_include_directories(fengyun4_support PUBLIC src .)

find_package(HDF5 QUIET COMPONENTS C HL)
if(HDF5_FOUND)
    target_compile_definitions(fengyun4_support PRIVATE FY4_USE_HDF5)
    target_include_directories(fengyun4_support PRIVATE ${HDF5_INCLUDE_DIRS})
    target_link_libraries(fengyun4_support PRIVATE ${HDF5_LIBRARIES} ${HDF5_HL_LIBRARIES})
elseif(WIN32 AND BUILD_MSVC)
    message(FATAL_ERROR "HDF5 C and HL libraries are required for the Windows FY-4 LRIT build")
endif()

if(MSVC OR BUILD_MSVC)
    install(TARGETS fengyun4_support DESTINATION ${CMAKE_INSTALL_LIBDIR}/satdump/plugins
            RUNTIME_DEPENDENCY_SET satdump_deps)
else()
    install(TARGETS fengyun4_support DESTINATION ${CMAKE_INSTALL_LIBDIR}/satdump/plugins)
endif()
