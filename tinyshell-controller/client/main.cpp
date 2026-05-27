#include "Client.h"
#include <cstdlib>

int main() {
  const char *host =
      std::getenv("TSH_HOST") ? std::getenv("TSH_HOST") : "127.0.0.1";
  int port =
      std::getenv("TSH_PORT") ? std::atoi(std::getenv("TSH_PORT")) : 4444;
  Client c(host, port);
  c.run();
  return 0;
}