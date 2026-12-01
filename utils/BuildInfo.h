#pragma once

#include <QString>

namespace Util {

// Git commit the binary was built from ("unknown" outside a git checkout;
// "<hash>-dirty.<n>" with uncommitted changes) and when that commit string
// was first built, as UTC "yyyy-MM-ddTHH:mm:ssZ".
QString buildCommit();
QString buildTime();

} // namespace Util
