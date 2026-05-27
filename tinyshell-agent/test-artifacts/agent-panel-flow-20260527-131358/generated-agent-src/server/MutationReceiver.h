#pragma once

#include "ShadowRunner.h"
#include "StructuredAuditLogger.h"
#include <string>

namespace tsh {

class MutationReceiver {
public:
  MutationReceiver(ShadowRunner *shadow_runner, PerformanceSampler *sampler,
                   StructuredAuditLogger *audit_logger) noexcept;

  std::string handle_post(const std::string &body, int *status) noexcept;

  static bool references_excluded_component(const PendingMutation &mutation) noexcept;

private:
  bool verify_signature(const PendingMutation &mutation,
                        const std::string &payload) const noexcept;
  void log_rejected(const std::string &detail,
                    const std::string &result) const noexcept;

  ShadowRunner *shadow_runner_ = nullptr;
  PerformanceSampler *sampler_ = nullptr;
  StructuredAuditLogger *audit_logger_ = nullptr;
};

} // namespace tsh
