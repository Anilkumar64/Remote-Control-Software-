#pragma once

#include "../common/SecureChannel.h"

#include <memory>
#include <string>

namespace tsh {

class AgentEnrollment;
class HttpApi;
class StructuredAuditLogger;

void run_uninstall_sequence(StructuredAuditLogger &audit,
                            AgentEnrollment &enrollment, HttpApi *api,
                            const std::string &controller_id);

void run_uninstall_sequence(StructuredAuditLogger &audit,
                            AgentEnrollment &enrollment, HttpApi *api,
                            const std::string &controller_id,
                            std::shared_ptr<SecureChannel> channel);

} // namespace tsh
