#pragma once
// ─────────────────────────────────────────────────────────────────────────────
//  RootShell.h  —  Admin PTY session that bypasses RiskScorer entirely
//
//  Dispatched from Server::handle_client() on "rootshell" command, when:
//    - trusted == true (controller is in trusted_controllers.txt)
//    - The bearer token presented in the HTTP connection has admin role
//      (TSH_ADMIN_TOKEN env var)
//
//  Identical wire protocol to PtySession but:
//    - Spawns /bin/bash as the process user (root when agent runs as root)
//    - Does NOT call Parser, PipelineValidator, or RiskScorer
//    - Records ALL output to StructuredAuditLogger for compliance
//    - Separate audit event type: "root_pty_session"
//
//  How to add to Server.cpp:
//    In handle_client(), after the "shell" branch add:
//
//      } else if (cmd == "rootshell") {
//          if (!trusted) {
//              response = "Forbidden: rootshell requires trusted controller\n";
//          } else {
//              audit_logger.log_event(controller_id, "rootshell_start",
//                                     client_ip, "started");
//              const std::string result =
//                  tsh::RootShell::run(sc, audit_logger, controller_id);
//              audit_logger.log_event(controller_id, "rootshell_end",
//                                     client_ip, "done");
//              response = result;
//              ok = result.empty();
//              if (ok) continue;
//          }
//
//    In Client.cpp, add "rootshell" branch that calls run_shell_session()
//    (the same PTY I/O loop — the difference is server-side only).
// ─────────────────────────────────────────────────────────────────────────────

#include "../common/SecureChannel.h"
#include "StructuredAuditLogger.h"

#include <string>

namespace tsh {

class RootShell {
public:
  // Runs an interactive /bin/bash PTY session.
  // Returns empty string on clean exit, error string otherwise.
  static std::string run(SecureChannel &sc, StructuredAuditLogger &audit_logger,
                         const std::string &controller_id);
};

} // namespace tsh