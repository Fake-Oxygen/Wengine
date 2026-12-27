// The CTest harness requires this assertion's diagnostic and SIGABRT.
#ifdef NDEBUG
#error                                                                                                                 \
    "WEngine test policy: NDEBUG must not be defined for test targets (would disable assert). Ensure the target links wengine_test_assert."
#endif

#include <cassert>

int main() {
  assert(false && "wengine assert probe: intentional failure");
  return 0;
}
