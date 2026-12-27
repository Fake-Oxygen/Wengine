#include "wengine/cli/shell.hpp"

#include <sstream>
#include <string>

int main() {
  wengine::cli::Shell shell;
  std::ostringstream output;
  const int status = shell.execute("ohm 12V 3A", output);
  return status == 0 && output.str().find("R = 4") != std::string::npos ? 0 : 1;
}
