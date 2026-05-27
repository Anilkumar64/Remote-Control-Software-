#pragma once

// Generated agents replace this file from AgentBirthConfig.h.template.
// Source builds read compile-time constants injected by CMake/tests.

#if defined(TEST_CONTROLLER_URL)
#define TSH_BIRTH_CONTROLLER_URL TEST_CONTROLLER_URL
#elif !defined(TSH_BIRTH_CONTROLLER_URL)
#define TSH_BIRTH_CONTROLLER_URL ""
#endif

#if defined(TEST_ENROLLMENT_TOKEN)
#define TSH_BIRTH_ENROLLMENT_TOKEN TEST_ENROLLMENT_TOKEN
#elif !defined(TSH_BIRTH_ENROLLMENT_TOKEN)
#define TSH_BIRTH_ENROLLMENT_TOKEN ""
#endif

#if defined(TEST_STUN_SERVER_URL)
#define TSH_BIRTH_STUN_SERVER_URL TEST_STUN_SERVER_URL
#elif !defined(TSH_BIRTH_STUN_SERVER_URL)
#define TSH_BIRTH_STUN_SERVER_URL ""
#endif

#if defined(TEST_TURN_SERVER_URL)
#define TSH_BIRTH_TURN_SERVER_URL TEST_TURN_SERVER_URL
#elif !defined(TSH_BIRTH_TURN_SERVER_URL)
#define TSH_BIRTH_TURN_SERVER_URL ""
#endif

#if defined(TEST_TURN_USERNAME)
#define TSH_BIRTH_TURN_USERNAME TEST_TURN_USERNAME
#elif !defined(TSH_BIRTH_TURN_USERNAME)
#define TSH_BIRTH_TURN_USERNAME ""
#endif

#if defined(TEST_TURN_PASSWORD)
#define TSH_BIRTH_TURN_PASSWORD TEST_TURN_PASSWORD
#elif !defined(TSH_BIRTH_TURN_PASSWORD)
#define TSH_BIRTH_TURN_PASSWORD ""
#endif

#if defined(TEST_AGENT_DISPLAY_NAME)
#define TSH_BIRTH_AGENT_DISPLAY_NAME TEST_AGENT_DISPLAY_NAME
#elif !defined(TSH_BIRTH_AGENT_DISPLAY_NAME)
#define TSH_BIRTH_AGENT_DISPLAY_NAME ""
#endif

#ifndef TSH_CONTROLLER_ID
#define TSH_CONTROLLER_ID ""
#endif

#ifndef TSH_CONTROLLER_CERT_SHA256
#define TSH_CONTROLLER_CERT_SHA256 ""
#endif

#if defined(TEST_MUTATION_RULEBOOK_JSON)
#define TSH_BIRTH_MUTATION_RULEBOOK_JSON TEST_MUTATION_RULEBOOK_JSON
#elif !defined(TSH_BIRTH_MUTATION_RULEBOOK_JSON)
#define TSH_BIRTH_MUTATION_RULEBOOK_JSON ""
#endif

namespace tsh {
namespace birth {

constexpr const char *CONTROLLER_URL = TSH_BIRTH_CONTROLLER_URL;
constexpr const char *ENROLLMENT_TOKEN = TSH_BIRTH_ENROLLMENT_TOKEN;
constexpr const char *STUN_SERVER_URL = TSH_BIRTH_STUN_SERVER_URL;
constexpr const char *TURN_SERVER_URL = TSH_BIRTH_TURN_SERVER_URL;
constexpr const char *TURN_USERNAME = TSH_BIRTH_TURN_USERNAME;
constexpr const char *TURN_PASSWORD = TSH_BIRTH_TURN_PASSWORD;
constexpr const char *AGENT_DISPLAY_NAME = TSH_BIRTH_AGENT_DISPLAY_NAME;

// Backward-compatible aliases for older TinyShell components.
constexpr const char *CONTROLLER_ID = TSH_CONTROLLER_ID;
constexpr const char *CONTROLLER_CERT_SHA256 = TSH_CONTROLLER_CERT_SHA256;
constexpr const char *MUTATION_RULEBOOK_JSON = TSH_BIRTH_MUTATION_RULEBOOK_JSON;

} // namespace birth
} // namespace tsh
