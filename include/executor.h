#ifndef MYSHELL_EXECUTOR_H
#define MYSHELL_EXECUTOR_H

#include "common.h"

// Execute a parsed pipeline; returns exit status (0-based) for foreground, 0 for background start
int run_pipeline(Pipeline *pl);

#endif // MYSHELL_EXECUTOR_H
