add_executable(satdump-regression regression.cpp)
target_link_libraries(satdump-regression PRIVATE satdump_core)

foreach(test resampler-float resampler-complex resampler-validation smart-resampler audio-resampler image ring-buffer)
    add_test(NAME ${test} COMMAND satdump-regression ${test})
    set_tests_properties(${test} PROPERTIES TIMEOUT 60)
endforeach()

add_test(NAME cli-version COMMAND satdump version)
