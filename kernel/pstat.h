#ifndef PSTAT_H
#define PSTAT_H

// Process states (moved here from proc.h so user programs like ps can use them)
enum procstate { UNUSED, USED, SLEEPING, RUNNABLE, RUNNING, ZOMBIE };

// From PA1: resource usage for the time command
struct rusage {
  uint cputime;   // CPU ticks used by the process
};

// PA2: per-process info returned by getprocs()
struct pstat {
  int pid;               // Process ID
  enum procstate state;  // Process state
  uint64 size;           // Size of process memory (bytes)
  int ppid;              // Parent process ID
  int priority;
  uint readytime;        // ticks when process last became RUNNABLE
  char name[16];         // Process command name
};

#endif
