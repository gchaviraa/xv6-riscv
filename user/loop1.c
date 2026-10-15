#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

int
main(void)
{
  int pid = getpid();
  printf("loop1 starting, pid=%d\n", pid);

  unsigned int i = 0;
  while(1){
    i++;
    if(i % 200000000 == 0)
      printf("loop1 (pid %d) alive\n", pid);
  }

  exit(0);
}
