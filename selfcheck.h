#ifndef SELFCHECK_H
#define SELFCHECK_H

#include <QStringList>

// Headless verification of the GPU simulation (NBody --check ...). Returns the process exit code:
// 0 when every check passed, 1 when one failed, 2 on a setup error.
int runSelfCheck(const QStringList& arguments);

#endif // SELFCHECK_H
