#pragma once
// gwb gslib … — list, show, bind and run GSLIB programs against a project.
#include <string>
#include <vector>

namespace gwb {

// args: everything after "gslib". Returns the process exit code:
//   0 success, 1 run failed or cancelled, 2 usage error, 3 binding/precondition error.
int gslib_main(const std::vector<std::string>& args);

}  // namespace gwb
