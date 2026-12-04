#include "hunmin.h"

#include "hunmin-version.h"

/* One home: the root CMakeLists.txt `project(hunmin ... VERSION x.y.z)` line,
 * rendered into hunmin-version.h at configure time. This function carried the
 * literal "0.1.0" while every other home said 0.3.0 and no test noticed
 * (issue #374, docs/SPEC-RELEASE.md REL15). */
const char *hunmin_version_string(void) { return HUNMIN_VERSION_STRING; }
int hunmin_abi_version(void) { return HUNMIN_ABI_VERSION; }
