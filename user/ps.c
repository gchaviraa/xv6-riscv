#include "kernel/param.h"
#include "kernel/types.h"
#include "kernel/pstat.h"
#include "user/user.h"

int
main(int argc, char **argv)
{
  static struct pstat uproc[NPROC];
  int nprocs;
  int i;
  char *state;
  uint now;
  int age;
  static char *states[] = {
    [SLEEPING]  "sleeping",
    [RUNNABLE]  "runnable",
    [RUNNING]   "running ",
    [ZOMBIE]    "zombie  "
  };

  nprocs = getprocs(uproc);
  if (nprocs < 0)
    exit(-1);

  now = uptime();   // current time in ticks

  printf("pid\tstate\t\tsize\tage\tprio\tppid\tname\n");
  for (i=0; i<nprocs; i++) {
    state = states[uproc[i].state];
    // age = ticks spent waiting in the ready queue (only for RUNNABLE processes)
    age = (uproc[i].state == RUNNABLE) ? now - uproc[i].readytime : 0;
    printf("%d\t%s\t%ld\t%d\t%d\t%d\t%s\n", uproc[i].pid, state,
           uproc[i].size, age, uproc[i].priority, uproc[i].ppid, uproc[i].name);
  }

  exit(0);
}
