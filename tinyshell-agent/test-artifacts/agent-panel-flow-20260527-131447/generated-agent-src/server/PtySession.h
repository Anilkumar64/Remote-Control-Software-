#pragma once

#include "../common/SecureChannel.h"
#include "StructuredAuditLogger.h"

#include <string>

namespace tsh {

class PtySession {
public:
  PtySession();
  ~PtySession();

  static std::string run(SecureChannel &sc,
                         StructuredAuditLogger &audit_logger);
  static void close_all_sessions();

private:
  explicit PtySession(int child_pid);
  void close();

  int child_pid_ = -1;
};

} // namespace tsh
