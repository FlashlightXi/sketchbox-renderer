// Compiles a sketch .cpp into a DLL with MSVC (found through vswhere/vcvars64) on a background thread.
#pragma once
#include <string>
#include <vector>

namespace builder {

struct Result {
  bool ok = false;
  std::string dll;                       // path of the built DLL
  std::vector<std::string> lines;        // compiler output
  double seconds = 0;
};

void prepare(const std::string& includeDir);   // starts finding the compiler in the background
bool ready();                                   // compiler environment found
std::string problem();                          // why not, if it failed
// Starts a build; poll() returns true once (with the result) when it finishes.
void start(const std::string& cpp, const std::string& outDir, int serial);
bool busy();
bool poll(Result& out);

}  // namespace builder
