/* SPDX-License-Identifier: Apache-2.0 */
/* MinGW has no alarm(). The CI job timeout bounds Windows runs instead. */
#ifdef _WIN32
#include <signal.h>
#include <unistd.h>
#define SIGALRM SIGINT
static __inline__ unsigned alarm(unsigned seconds)
{
    (void)seconds;
    return 0;
}
#endif
