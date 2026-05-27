cmake_minimum_required(VERSION 3.20)
project(TinyShell_Controller LANGUAGES CXX)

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

find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

# ── Security layer ────────────────────────────────────────────────────────────
add_library(tsh_security STATIC common/SecureChannel.cpp)
target_include_directories(tsh_security PUBLIC
    ${CMAKE_SOURCE_DIR}/common
    ${CMAKE_SOURCE_DIR}/common/transport
    ${CMAKE_SOURCE_DIR}/config
    ${OPENSSL_INCLUDE_DIR}
)
target_link_libraries(tsh_security PUBLIC
    OpenSSL::SSL OpenSSL::Crypto Threads::Threads)

# ── CLI client runtime ────────────────────────────────────────────────────────
add_library(tsh_client_runtime STATIC
    client/Client.cpp
    common/transport/UdpTransport.h)
target_include_directories(tsh_client_runtime PUBLIC
    ${CMAKE_SOURCE_DIR}/common
    ${CMAKE_SOURCE_DIR}/common/transport
    ${CMAKE_SOURCE_DIR}/client
    ${CMAKE_SOURCE_DIR}/config
    ${OPENSSL_INCLUDE_DIR}
)
target_link_libraries(tsh_client_runtime PUBLIC tsh_security)

# ── CLI executable ────────────────────────────────────────────────────────────
add_executable(tsh_controller client/main.cpp)
target_include_directories(tsh_controller PRIVATE ${CMAKE_SOURCE_DIR}/client)
target_link_libraries(tsh_controller PRIVATE tsh_client_runtime)

# ── Controller GUI ────────────────────────────────────────────────────────────
find_package(Qt6 QUIET COMPONENTS Core Widgets Network)
if(Qt6_FOUND)
  message(STATUS "[TinyShell Controller] Building GUI with Qt6")
  set(CMAKE_AUTOMOC ON)

  file(GLOB GUI_HEADERS "gui/*.h")
  add_executable(tsh_controller_gui
      gui/main_gui.cpp
      BondKeeper.cpp
      BondKeeper.h
      ${GUI_HEADERS})
  add_executable(tsh_gui ALIAS tsh_controller_gui)
  target_include_directories(tsh_controller_gui PRIVATE
      ${CMAKE_SOURCE_DIR}
      ${CMAKE_SOURCE_DIR}/gui
      ${CMAKE_SOURCE_DIR}/common
      ${CMAKE_SOURCE_DIR}/common/transport
      ${CMAKE_SOURCE_DIR}/config
      ${OPENSSL_INCLUDE_DIR}
  )
  target_link_libraries(tsh_controller_gui PRIVATE
      Qt6::Core Qt6::Widgets Qt6::Network
      OpenSSL::SSL OpenSSL::Crypto)
else()
  message(WARNING "[TinyShell Controller] Qt not found — GUI will not be built. Install Qt6 to get the full control panel.")
endif()

include(CTest)
if(BUILD_TESTING AND Qt6_FOUND AND TARGET tsh_controller_gui)
  find_package(Python3 QUIET COMPONENTS Interpreter)
  find_program(XVFB_RUN_EXECUTABLE xvfb-run)
  find_program(XDOTOOL_EXECUTABLE xdotool)
  set(TSH_CONTROLLER_API_CANDIDATE
      "${CMAKE_SOURCE_DIR}/../tinyshell-agent/build/tsh_controller_api")
  if(Python3_Interpreter_FOUND AND XVFB_RUN_EXECUTABLE AND
     XDOTOOL_EXECUTABLE AND EXISTS "${TSH_CONTROLLER_API_CANDIDATE}")
    add_test(
      NAME test_gui_human_flow
      COMMAND
        ${XVFB_RUN_EXECUTABLE} -a -s "-screen 0 1440x1000x24"
        ${Python3_EXECUTABLE}
        ${CMAKE_SOURCE_DIR}/tests/test_gui_human_flow.py
        --controller-dir ${CMAKE_SOURCE_DIR}
        --controller-gui $<TARGET_FILE:tsh_controller_gui>
        --controller-api ${TSH_CONTROLLER_API_CANDIDATE})
    set_tests_properties(test_gui_human_flow PROPERTIES
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
      TIMEOUT 360)
  endif()
endif()
