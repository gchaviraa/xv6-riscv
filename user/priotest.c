#include "kernel/types.h"
#include "user/user.h"

// Tests getpriority(), setpriority(), and priority inheritance.
int
main(void)
{
  printf("starting priority: %d\n", getpriority());

  setpriority(10);
  printf("after setpriority(10): %d\n", getpriority());

  printf("setpriority(70) returned %d (expect -1)\n", setpriority(70));
  printf("priority still: %d\n", getpriority());

  if(fork() == 0){
    printf("child inherited priority: %d\n", getpriority());
    exit(0);
  }
  wait(0);
  exit(0);
}
