#include "kernel/types.h"
#include "user/user.h"

#define NCHILD  4
#define MAXPRIO 49

// Results each child sends back to the parent through a pipe.
struct result { int pid, prio, response, turnaround; };

// Burn CPU time.
static void
work(int n)
{
  volatile int x = 0;
  for (int i = 0; i < n; i++)
    for (int j = 0; j < 1000000; j++)
      x++;
}

int
main(int argc, char *argv[])
{
  int prios[NCHILD] = {5, 10, 20, 40};   // ascending on purpose
  int loops = (argc > 1) ? atoi(argv[1]) : 100;
  int fd[2], t0, i;
  struct result r;
  int sumresp = 0, sumturn = 0;

  pipe(fd);
  setpriority(MAXPRIO);       // parent outranks children while forking
  t0 = uptime();              // all children "arrive" at t0

  for (i = 0; i < NCHILD; i++) {
    setpriority(prios[i]);    // child inherits this priority
    if (fork() == 0) {
      int first = uptime();   // first time this child got the CPU
      work(loops);
      r.pid = getpid();
      r.prio = prios[i];
      r.response = first - t0;
      r.turnaround = uptime() - t0;
      write(fd[1], &r, sizeof(r));
      exit(0);
    }
    setpriority(MAXPRIO);     // back on top to keep forking
  }
  close(fd[1]);

  printf("pid\tprio\tresponse\tturnaround   (in completion order)\n");
  while (read(fd[0], &r, sizeof(r)) == sizeof(r)) {
    printf("%d\t%d\t%d\t\t%d\n", r.pid, r.prio, r.response, r.turnaround);
    sumresp += r.response;
    sumturn += r.turnaround;
  }
  for (i = 0; i < NCHILD; i++)
    wait(0);

  printf("avg response   = %d.%d ticks\n", sumresp / NCHILD, (sumresp * 10 / NCHILD) % 10);
  printf("avg turnaround = %d.%d ticks\n", sumturn / NCHILD, (sumturn * 10 / NCHILD) % 10);
  exit(0);
}
