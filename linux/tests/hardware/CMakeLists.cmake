add_executable(test_encoder_color
  tests/hardware/encode_color.c
  src/encoder/tr_encoder_vaapi.c src/encoder/tr_vaapi_device.c
  src/encoder/tr_vaapi_upload.c src/encoder/tr_vaapi_bitstream.c src/encoder/tr_vaapi_buffers.c)
target_include_directories(test_encoder_color PRIVATE include src)
target_compile_options(test_encoder_color PRIVATE -Wall -Wextra -Werror)
target_link_libraries(test_encoder_color PRIVATE dl pthread)
pkg_check_modules(GBM QUIET IMPORTED_TARGET gbm)
if(GBM_FOUND)
  target_compile_definitions(test_encoder_color PRIVATE TR_TEST_GBM=1)
  target_link_libraries(test_encoder_color PRIVATE PkgConfig::GBM)
endif()
if(Python3_Interpreter_FOUND)
  add_test(NAME test_encoder_color COMMAND ${Python3_EXECUTABLE}
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/hardware/encoder_contract.py" $<TARGET_FILE:test_encoder_color>)
  add_test(NAME test_vaapi_hevc_dimensions COMMAND ${Python3_EXECUTABLE}
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/hardware/hevc_dimensions.py" $<TARGET_FILE:test_encoder_color>)
  set_tests_properties(test_encoder_color test_vaapi_hevc_dimensions PROPERTIES SKIP_RETURN_CODE 77)
endif()
