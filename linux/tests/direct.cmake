  add_executable(test_local_auth
    tests/test_local_auth.c
    src/tr_settings.c
    src/tr_json.c
  )
  target_link_libraries(test_local_auth PRIVATE tailhttp)
  target_include_directories(test_local_auth PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${TR_SHARED_DIR}"
  )
  target_compile_definitions(test_local_auth PRIVATE _GNU_SOURCE)
  target_compile_options(test_local_auth PRIVATE
    -Wall -Wextra -Werror
    $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>
  )
  add_test(NAME test_local_auth COMMAND test_local_auth)

  add_executable(test_direct_token_persistence
    tests/contracts/test_direct_token_persistence.c
    ${TR_DIRECT_SOURCES}
    src/host/tr_host.c
    src/tr_settings.c
    src/tr_json.c
  )
  target_include_directories(test_direct_token_persistence PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/../tailrtc/include"
  )
  target_compile_definitions(test_direct_token_persistence PRIVATE
    TAILREMOTE_VERSION="${TAILREMOTE_VERSION}"
    _GNU_SOURCE
  )
  target_compile_options(test_direct_token_persistence PRIVATE
    -Wall -Wextra -Werror
    $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>
  )
  target_link_libraries(test_direct_token_persistence PRIVATE tailhttp pthread dl)
  add_test(NAME test_direct_token_persistence COMMAND test_direct_token_persistence)

  add_executable(test_cli_subcommands
    tests/contracts/test_cli_subcommands.c
    src/tr_settings.c
    src/tr_json.c
  )
  target_include_directories(test_cli_subcommands PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
  )
  target_compile_definitions(test_cli_subcommands PRIVATE _GNU_SOURCE)
  target_compile_options(test_cli_subcommands PRIVATE
    -Wall -Wextra -Werror
    $<$<C_COMPILER_ID:GNU>:-Wno-format-truncation>
  )
  target_link_libraries(test_cli_subcommands PRIVATE pthread)
  add_test(NAME test_cli_subcommands COMMAND test_cli_subcommands $<TARGET_FILE:tailremote>)

  add_executable(test_direct_host tests/contracts/direct_host.c src/host/tr_host_offer.c)
  target_compile_definitions(test_direct_host PRIVATE
    tr_capture_list_displays=tr_test_displays tr_tailscale_local_ipv4s=tr_test_addresses)
  target_link_libraries(test_direct_host PRIVATE tailremote_core)
  find_package(Python3 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_test(NAME test_direct_protocol COMMAND ${Python3_EXECUTABLE}
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/contracts/test_direct_protocol.py"
      $<TARGET_FILE:test_direct_host> $<TARGET_FILE:tailremote>)
  endif()

  add_executable(test_direct_share tests/contracts/test_direct_share.c)
  target_link_libraries(test_direct_share PRIVATE tailremote_core)
  add_test(NAME test_direct_share COMMAND test_direct_share)
