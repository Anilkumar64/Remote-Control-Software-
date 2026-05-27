#include "common/Parser.h"

#include <cstddef>
#include <cstdint>
#include <string>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t *data,
                                      std::size_t size) {
  std::string input(reinterpret_cast<const char *>(data), size);
  try {
    (void)tsh::Parser::parse_pipeline(input);
  } catch (...) {
  }
  return 0;
}
