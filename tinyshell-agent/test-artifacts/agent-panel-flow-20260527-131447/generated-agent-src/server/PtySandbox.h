#pragma once

namespace tsh {

class PtySandbox {
public:
  static bool is_available() {
#ifdef __linux__
    return true;
#else
    return false;
#endif
  }
};

} // namespace tsh
