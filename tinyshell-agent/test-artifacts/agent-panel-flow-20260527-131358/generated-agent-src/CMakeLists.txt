cmake_minimum_required(VERSION 3.20)
project(TinyShell_Agent LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(CMAKE_BUILD_TYPE STREQUAL "Release")
  add_compile_options(
    -O2 -Wall -Wextra -Werror
    -fstack-protector-strong
    -D_FORTIFY_SOURCE=2
    -fPIE
  )
  add_link_options(-Wl,-z,relro,-z,now -pie)
endif()

option(TSH_ALLOW_PTY "Enable interactive PTY sessions (DO NOT enable in production)" OFF)
option(TSH_ENABLE_ROOTSHELL "Enable privileged rootshell PTY sessions" OFF)
option(TSH_ENABLE_NAT "Enable NAT traversal enrollment metadata" ON)
option(TSH_STATIC_BUILD "Build portable static binary for deployment" OFF)
option(TSH_REQUIRE_AGENT_PANEL "Fail configure when Qt6 is unavailable for tsh_agent_panel" OFF)

if(TSH_STATIC_BUILD)
  # Link OpenSSL statically when static OpenSSL archives are available.
  set(OPENSSL_USE_STATIC_LIBS TRUE)
endif()

find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

if(TSH_STATIC_BUILD)
  message(STATUS "[TinyShell] Static portable build enabled")
endif()

# ── Shared security layer ────────────────────────────────────────────────────
add_library(tsh_security STATIC
    common/SecureChannel.cpp
    common/NonceGate.cpp)
target_include_directories(tsh_security PUBLIC
    ${CMAKE_SOURCE_DIR}/common
    ${CMAKE_SOURCE_DIR}/common/transport
    ${CMAKE_SOURCE_DIR}/config
    ${OPENSSL_INCLUDE_DIR}
)
target_link_libraries(tsh_security PUBLIC
    OpenSSL::SSL OpenSSL::Crypto Threads::Threads)

# ── OS primitives ────────────────────────────────────────────────────────────
add_library(tsh_infrastructure STATIC common/ProcReader.cpp)
target_include_directories(tsh_infrastructure PUBLIC ${CMAKE_SOURCE_DIR}/common)

set(AGENT_RUNTIME_SOURCES
    server/Server.cpp
    server/AgentIdentity.cpp
    server/ControllerTrust.cpp
    server/ExecutionEventBus.cpp
    server/Metrics.cpp
    server/MutationGene.cpp
    server/MutationReceiver.cpp
    server/PerformanceSampler.cpp
    server/PtySession.cpp
    server/RollbackStack.cpp
    server/SelfHealingEngine.cpp
    server/ShadowRunner.cpp
    server/StructuredAuditLogger.cpp
    server/UninstallSequence.cpp
    common/Parser.cpp
    common/transport/UdpTransport.h)
if(TSH_ENABLE_ROOTSHELL)
  list(APPEND AGENT_RUNTIME_SOURCES server/RootShell.cpp)
endif()

# ── Agent (server) runtime ───────────────────────────────────────────────────
add_library(tsh_agent_runtime STATIC ${AGENT_RUNTIME_SOURCES})
target_include_directories(tsh_agent_runtime PUBLIC
    ${CMAKE_SOURCE_DIR}/common
    ${CMAKE_SOURCE_DIR}/common/transport
    ${CMAKE_SOURCE_DIR}/server
    ${CMAKE_SOURCE_DIR}/config
    ${OPENSSL_INCLUDE_DIR}
)
target_link_libraries(tsh_agent_runtime PUBLIC
    tsh_security tsh_infrastructure
    OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
if(TSH_ALLOW_PTY)
  target_compile_definitions(tsh_agent_runtime PRIVATE TSH_ALLOW_PTY=1)
  message(STATUS "[TinyShell] PTY support enabled - do NOT deploy this binary to production")
endif()
target_compile_definitions(tsh_agent_runtime PRIVATE
    TSH_ENABLE_ROOTSHELL=$<BOOL:${TSH_ENABLE_ROOTSHELL}>)
if(TSH_ENABLE_NAT)
  target_compile_definitions(tsh_agent_runtime PRIVATE TSH_ENABLE_NAT=1)
endif()

# ── Agent executable ─────────────────────────────────────────────────────────
add_executable(tsh_agent server/main.cpp)
target_include_directories(tsh_agent PRIVATE
    ${CMAKE_SOURCE_DIR}/server
    ${CMAKE_SOURCE_DIR}/config
)
target_link_libraries(tsh_agent PRIVATE tsh_agent_runtime)

add_executable(tsh_controller_api server/controller_api_main.cpp)
target_include_directories(tsh_controller_api PRIVATE
    ${CMAKE_SOURCE_DIR}/common
    ${CMAKE_SOURCE_DIR}/common/transport
    ${CMAKE_SOURCE_DIR}/server
    ${CMAKE_SOURCE_DIR}/config
    ${OPENSSL_INCLUDE_DIR}
)
target_link_libraries(tsh_controller_api PRIVATE tsh_agent_runtime)

if(TSH_STATIC_BUILD)
  target_link_options(tsh_agent PRIVATE
    -static-libgcc
    -static-libstdc++
  )

  if(CMAKE_BUILD_TYPE STREQUAL "Release" AND CMAKE_STRIP)
    add_custom_command(TARGET tsh_agent POST_BUILD
      COMMAND ${CMAKE_STRIP} --strip-all $<TARGET_FILE:tsh_agent>
      COMMENT "Stripping binary for deployment"
    )
  endif()
endif()

# ── Tests ────────────────────────────────────────────────────────────────────
include(CTest)
if(BUILD_TESTING)
  add_executable(test_transport tests/test_transport.cpp)
  target_include_directories(test_transport PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_transport PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_transport PRIVATE cxx_std_17)
  add_test(NAME test_transport COMMAND test_transport)

  add_executable(test_secure_channel
      tests/test_secure_channel.cpp
      common/SecureChannel.cpp
      common/NonceGate.cpp)
  target_include_directories(test_secure_channel PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_secure_channel PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_secure_channel PRIVATE cxx_std_17)
  target_link_libraries(test_secure_channel PRIVATE
      OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
  add_test(NAME test_secure_channel COMMAND test_secure_channel)

  add_executable(test_nonce_gate
      tests/test_nonce_gate.cpp
      common/NonceGate.cpp)
  target_include_directories(test_nonce_gate PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_nonce_gate PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_nonce_gate PRIVATE cxx_std_17)
  target_link_libraries(test_nonce_gate PRIVATE OpenSSL::Crypto Threads::Threads)
  add_test(NAME test_nonce_gate COMMAND test_nonce_gate)

  add_executable(test_threadpool tests/test_threadpool.cpp)
  target_include_directories(test_threadpool PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_threadpool PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_threadpool PRIVATE cxx_std_17)
  target_link_libraries(test_threadpool PRIVATE Threads::Threads)
  add_test(NAME test_threadpool COMMAND test_threadpool)

  add_executable(test_execution_guard tests/test_execution_guard.cpp)
  target_include_directories(test_execution_guard PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_execution_guard PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_execution_guard PRIVATE cxx_std_17)
  target_link_libraries(test_execution_guard PRIVATE Threads::Threads)
  add_test(NAME test_execution_guard COMMAND test_execution_guard)

  add_executable(test_proc_reader
      tests/test_proc_reader.cpp
      common/ProcReader.cpp)
  target_include_directories(test_proc_reader PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_proc_reader PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_proc_reader PRIVATE cxx_std_17)
  add_test(NAME test_proc_reader COMMAND test_proc_reader)

  add_executable(test_executor
      tests/test_executor.cpp
      common/ProcReader.cpp)
  target_include_directories(test_executor PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_executor PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_executor PRIVATE cxx_std_17)
  add_test(NAME test_executor COMMAND test_executor)

  add_executable(test_event_bus
      tests/test_event_bus.cpp
      server/ExecutionEventBus.cpp)
  target_include_directories(test_event_bus PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_event_bus PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_event_bus PRIVATE cxx_std_17)
  target_link_libraries(test_event_bus PRIVATE Threads::Threads)
  add_test(NAME test_event_bus COMMAND test_event_bus)

  add_executable(test_audit_logger
      tests/test_audit_logger.cpp
      server/StructuredAuditLogger.cpp)
  target_include_directories(test_audit_logger PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_audit_logger PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_audit_logger PRIVATE cxx_std_17)
  target_link_libraries(test_audit_logger PRIVATE Threads::Threads)
  add_test(NAME test_audit_logger COMMAND test_audit_logger)

  add_executable(test_metrics
      tests/test_metrics.cpp
      server/Metrics.cpp)
  target_include_directories(test_metrics PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_metrics PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_metrics PRIVATE cxx_std_17)
  target_link_libraries(test_metrics PRIVATE Threads::Threads)
  add_test(NAME test_metrics COMMAND test_metrics)

  add_executable(test_controller_trust
      tests/test_controller_trust.cpp
      server/ControllerTrust.cpp)
  target_include_directories(test_controller_trust PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_controller_trust PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_controller_trust PRIVATE cxx_std_17)
  target_link_libraries(test_controller_trust PRIVATE Threads::Threads)
  add_test(NAME test_controller_trust COMMAND test_controller_trust)

  add_executable(test_birth_config tests/test_birth_config.cpp)
  target_include_directories(test_birth_config PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_birth_config PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_birth_config PRIVATE cxx_std_17)
  target_compile_definitions(test_birth_config PRIVATE
      TEST_CONTROLLER_URL="https://controller.test"
      TEST_ENROLLMENT_TOKEN="0123456789abcdef"
      TEST_STUN_SERVER_URL="stun:stun.test:3478"
      TEST_TURN_SERVER_URL="turn:turn.test:3478"
      TEST_TURN_USERNAME="turn-user"
      TEST_TURN_PASSWORD="turn-password"
      TEST_AGENT_DISPLAY_NAME="test-agent")
  add_test(NAME test_birth_config COMMAND test_birth_config)

  add_executable(test_pty_session
      tests/test_pty_session.cpp
      server/PtySession.cpp
      server/StructuredAuditLogger.cpp
      common/SecureChannel.cpp
      common/NonceGate.cpp)
  target_include_directories(test_pty_session PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_pty_session PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_pty_session PRIVATE cxx_std_17)
  target_link_libraries(test_pty_session PRIVATE
      OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
  add_test(NAME test_pty_session COMMAND test_pty_session)

  add_executable(test_root_shell
      tests/test_root_shell.cpp
      server/RootShell.cpp
      server/StructuredAuditLogger.cpp
      common/SecureChannel.cpp
      common/NonceGate.cpp)
  target_include_directories(test_root_shell PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_root_shell PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_root_shell PRIVATE cxx_std_17)
  target_link_libraries(test_root_shell PRIVATE
      OpenSSL::SSL OpenSSL::Crypto Threads::Threads)
  add_test(NAME test_root_shell COMMAND test_root_shell)

  add_executable(test_stun_client tests/test_stun_client.cpp)
  target_include_directories(test_stun_client PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_stun_client PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_stun_client PRIVATE cxx_std_17)
  add_test(NAME test_stun_client COMMAND test_stun_client)
  set_tests_properties(test_stun_client PROPERTIES
      LABELS network
      TIMEOUT 15)

  add_executable(test_turn_relay tests/test_turn_relay.cpp)
  target_include_directories(test_turn_relay PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_turn_relay PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_turn_relay PRIVATE cxx_std_17)
  target_link_libraries(test_turn_relay PRIVATE OpenSSL::Crypto)
  add_test(NAME test_turn_relay COMMAND test_turn_relay)

  add_executable(test_agent_enrollment_nat tests/test_agent_enrollment_nat.cpp)
  target_include_directories(test_agent_enrollment_nat PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_agent_enrollment_nat PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_agent_enrollment_nat PRIVATE cxx_std_17)
  add_test(NAME test_agent_enrollment_nat COMMAND test_agent_enrollment_nat)
  set_tests_properties(test_agent_enrollment_nat PROPERTIES
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

  add_executable(test_enrollment_resilience tests/test_enrollment_resilience.cpp)
  target_include_directories(test_enrollment_resilience PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_enrollment_resilience PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_enrollment_resilience PRIVATE cxx_std_17)
  add_test(NAME test_enrollment_resilience COMMAND test_enrollment_resilience)
  set_tests_properties(test_enrollment_resilience PROPERTIES
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})

  add_executable(test_brutal_self_healing tests/test_brutal_self_healing.cpp)
  target_include_directories(test_brutal_self_healing PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_brutal_self_healing PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_brutal_self_healing PRIVATE cxx_std_17)
  target_link_libraries(test_brutal_self_healing PRIVATE tsh_agent_runtime)
  add_test(NAME test_brutal_self_healing COMMAND test_brutal_self_healing)
  set_tests_properties(test_brutal_self_healing PROPERTIES
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
      TIMEOUT 30)

  find_package(Python3 COMPONENTS Interpreter)
  if(Python3_Interpreter_FOUND)
    add_test(NAME test_brutal_agent_controller_flow
      COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_SOURCE_DIR}/tests/test_brutal_agent_controller_flow.py
        --agent-source ${CMAKE_SOURCE_DIR}
        --controller-api $<TARGET_FILE:tsh_controller_api>)
    set_tests_properties(test_brutal_agent_controller_flow PROPERTIES
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        TIMEOUT 240)
  endif()

  add_executable(test_config tests/test_config.cpp)
  target_include_directories(test_config PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_config PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_config PRIVATE cxx_std_17)
  add_test(NAME test_config COMMAND test_config)

  add_executable(test_agent_identity
      tests/test_agent_identity.cpp
      server/AgentIdentity.cpp)
  target_include_directories(test_agent_identity PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_agent_identity PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_agent_identity PRIVATE cxx_std_17)
  target_link_libraries(test_agent_identity PRIVATE
      OpenSSL::Crypto Threads::Threads)
  add_test(NAME test_agent_identity COMMAND test_agent_identity)

  add_executable(test_parser
      tests/test_parser.cpp
      common/Parser.cpp)
  target_include_directories(test_parser PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_parser PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_parser PRIVATE cxx_std_17)
  add_test(NAME test_parser COMMAND test_parser)

  add_executable(test_risk_scorer
      tests/test_risk_scorer.cpp
      common/Parser.cpp)
  target_include_directories(test_risk_scorer PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_risk_scorer PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_risk_scorer PRIVATE cxx_std_17)
  add_test(NAME test_risk_scorer COMMAND test_risk_scorer)

  add_executable(test_pipeline_integration
      tests/test_pipeline_integration.cpp
      common/Parser.cpp
      common/ProcReader.cpp)
  target_include_directories(test_pipeline_integration PRIVATE ${CMAKE_SOURCE_DIR})
  target_compile_options(test_pipeline_integration PRIVATE -Wall -Wextra -Werror)
  target_compile_features(test_pipeline_integration PRIVATE cxx_std_17)
  target_link_libraries(test_pipeline_integration PRIVATE Threads::Threads)
  add_test(NAME test_pipeline_integration COMMAND test_pipeline_integration)

  find_package(GTest REQUIRED)
  add_executable(tsh_unit_tests
      tests/unit_tests.cpp
      server/ControllerTrust.cpp
      server/AgentIdentity.cpp
      common/Parser.cpp)
  target_include_directories(tsh_unit_tests PRIVATE
      ${CMAKE_SOURCE_DIR}
      ${CMAKE_SOURCE_DIR}/common
      ${CMAKE_SOURCE_DIR}/server
      ${CMAKE_SOURCE_DIR}/config
      ${OPENSSL_INCLUDE_DIR}
  )
  target_link_libraries(tsh_unit_tests PRIVATE
      GTest::gtest_main OpenSSL::SSL OpenSSL::Crypto)
  target_compile_definitions(tsh_unit_tests PRIVATE
      TSH_CONTROLLER_ID="unit-test-controller")
  include(GoogleTest)
  gtest_discover_tests(tsh_unit_tests)

  if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    add_executable(tsh_parser_fuzzer
        tests/fuzz_parse_pipeline.cpp
        common/Parser.cpp)
    target_include_directories(tsh_parser_fuzzer PRIVATE
        ${CMAKE_SOURCE_DIR}
        ${CMAKE_SOURCE_DIR}/common
        ${CMAKE_SOURCE_DIR}/config
    )
    target_compile_options(tsh_parser_fuzzer PRIVATE -fsanitize=fuzzer,address)
    target_link_options(tsh_parser_fuzzer PRIVATE -fsanitize=fuzzer,address)
  endif()
endif()

# ── Agent GUI (optional — local status panel on target machine) ───────────────
find_package(Qt6 QUIET COMPONENTS Core Widgets Network)
if(Qt6_FOUND)
  set(CMAKE_AUTOMOC ON)
  file(GLOB GUI_HEADERS "gui/*.h")
  add_executable(tsh_agent_panel gui/main_server_gui.cpp ${GUI_HEADERS})
  target_include_directories(tsh_agent_panel PRIVATE
      ${CMAKE_SOURCE_DIR}/gui
      ${CMAKE_SOURCE_DIR}/common
      ${CMAKE_SOURCE_DIR}/common/transport
      ${CMAKE_SOURCE_DIR}/config
      ${OPENSSL_INCLUDE_DIR}
  )
  target_link_libraries(tsh_agent_panel PRIVATE
      Qt6::Core Qt6::Widgets Qt6::Network
      OpenSSL::SSL OpenSSL::Crypto)
  if(TSH_ENABLE_NAT)
    target_compile_definitions(tsh_agent_panel PRIVATE TSH_ENABLE_NAT=1)
  endif()
  if(BUILD_TESTING)
    find_package(Python3 QUIET COMPONENTS Interpreter)
    find_program(XVFB_RUN_EXECUTABLE xvfb-run)
    find_program(XDOTOOL_EXECUTABLE xdotool)
    find_program(OPENSSL_COMMAND openssl)
    find_program(IMAGEMAGICK_IMPORT_EXECUTABLE import)
    find_program(SCROT_EXECUTABLE scrot)
    set(TSH_SCREENSHOT_TOOL_FOUND FALSE)
    if(IMAGEMAGICK_IMPORT_EXECUTABLE OR SCROT_EXECUTABLE)
      set(TSH_SCREENSHOT_TOOL_FOUND TRUE)
    endif()
    if(Python3_Interpreter_FOUND AND XVFB_RUN_EXECUTABLE AND
       XDOTOOL_EXECUTABLE AND OPENSSL_COMMAND AND TSH_SCREENSHOT_TOOL_FOUND)
      add_test(NAME test_agent_panel_flow
        COMMAND ${XVFB_RUN_EXECUTABLE} -a -s "-screen 0 1500x1000x24"
          ${Python3_EXECUTABLE}
          ${CMAKE_SOURCE_DIR}/tests/test_agent_panel_flow.py
          --agent-dir ${CMAKE_SOURCE_DIR}
          --agent-bin $<TARGET_FILE:tsh_agent>
          --agent-panel $<TARGET_FILE:tsh_agent_panel>)
      set_tests_properties(test_agent_panel_flow PROPERTIES
          WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
          TIMEOUT 240)
    endif()
  endif()
  message(STATUS "[TinyShell Agent] GUI panel will be built (Qt6)")
else()
  if(TSH_REQUIRE_AGENT_PANEL)
    message(FATAL_ERROR "[TinyShell Agent] Qt6 is required for tsh_agent_panel. Install qt6-base-dev or disable TSH_REQUIRE_AGENT_PANEL.")
  endif()
  message(STATUS "[TinyShell Agent] Qt not found — agent panel skipped (daemon still builds)")
endif()
