#pragma once

#include "ExecutionEventBus.h"
#include "HttpApi.h"
#include "Metrics.h"
#include "AgentEnrollment.h"
#include "MutationGene.h"
#include "SelfHealingEngine.h"
#include "StructuredAuditLogger.h"
#include <atomic>
#include <memory>
#include <string>

class Server {
public:
  Server(int port = 4444);
  void set_executable_path(std::string path);
  void run();

private:
  static void handle_client(int client_fd, std::string client_ip,
                            tsh::Metrics &metrics,
                            tsh::ExecutionEventBus &event_bus,
                            std::shared_ptr<tsh::StructuredAuditLogger>
                                audit_logger,
                            std::shared_ptr<tsh::HttpApi> http_api,
                            std::shared_ptr<tsh::AgentEnrollment> enrollment);
  int port_;
  std::string executable_path_;
};
