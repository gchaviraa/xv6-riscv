// appendtest: large O_APPEND writes must land as ONE contiguous piece.
// A large record is BIGSZ bytes: BIGSZ-1 copies of one letter, then '\n'.
// A small record is SMALLSZ bytes: SMALLSZ-1 copies of a letter, then '\n'.
// The checker walks the file record by record: a large record that was
// split by another process's append shows up as a short run of letters.
// usage: appendtest            run all tests
//        appendtest <name>     run tests whose name starts with <name>

#include "kernel/types.h"
#include "kernel/stat.h"
#include "kernel/fcntl.h"
#include "user/user.h"

#define BIGSZ 8192      // > one filewrite chunk (3072 bytes)
#define SMALLSZ 16
#define NBIG 8          // large records per process
#define NSMALL 400      // small records

static char *curtest;
static int failures;

// Fill rec with n-1 copies of c, then '\n'.
static void
mkrec(char *rec, int n, char c)
{
  memset(rec, c, n - 1);
  rec[n - 1] = '\n';
}

// Append nrec records of size sz filled with c, using O_APPEND.
static void
appender(char *path, int nrec, int sz, char c)
{
  char *rec = malloc(sz);
  int fd = open(path, O_WRONLY | O_APPEND);
  if (fd < 0 || rec == 0)
    exit(1);
  mkrec(rec, sz, c);
  for (int i = 0; i < nrec; i++)
    if (write(fd, rec, sz) != sz)
      exit(1);
  close(fd);
  exit(0);
}

// Read the whole file and check that it is a sequence of complete
// records. Letters in big[] must form BIGSZ records, all others SMALLSZ.
// count[c] gets the number of records of each letter.
static int
check(char *path, char *big, int *count)
{
  struct stat st;
  if (stat(path, &st) < 0)
    return -1;
  char *buf = malloc(st.size);
  int fd = open(path, O_RDONLY);
  int n = 0, r;
  while (n < st.size && (r = read(fd, buf + n, st.size - n)) > 0)
    n += r;
  close(fd);
  if (n != st.size) {
    free(buf);
    return -1;
  }
  int p = 0;
  while (p < n) {
    char c = buf[p];
    int sz = strchr(big, c) ? BIGSZ : SMALLSZ;
    if (p + sz > n) {
      printf("  record at offset %d is cut short (file ends)\n", p);
      free(buf);
      return -1;
    }
    for (int j = 0; j < sz - 1; j++) {
      if (buf[p + j] != c) {
        printf("  record '%c' at offset %d is split: byte %d is '%c'\n",
               c, p, j, buf[p + j]);
        free(buf);
        return -1;
      }
    }
    if (buf[p + sz - 1] != '\n') {
      printf("  record '%c' at offset %d has no newline\n", c, p);
      free(buf);
      return -1;
    }
    count[(int)c]++;
    p += sz;
  }
  free(buf);
  return 0;
}

static void
fresh(char *path)
{
  int fd = open(path, O_CREATE | O_TRUNC | O_WRONLY);
  close(fd);
}

static int
waitall(int n)
{
  int st, bad = 0;
  for (int i = 0; i < n; i++) {
    wait(&st);
    if (st != 0)
      bad = 1;
  }
  return bad;
}

#define FAIL(msg)                                   \
  do {                                              \
    printf("  FAIL %s: %s\n", curtest, msg);        \
    failures++;                                     \
    unlink("apt_f");                                \
    return;                                         \
  } while (0)

// Test 1: two processes each append NBIG large records at the same time.
static void
big_big(void)
{
  static int count[256];
  memset(count, 0, sizeof(count));
  fresh("apt_f");
  if (fork() == 0)
    appender("apt_f", NBIG, BIGSZ, 'A');
  if (fork() == 0)
    appender("apt_f", NBIG, BIGSZ, 'B');
  if (waitall(2))
    FAIL("an appender's write failed");
  if (check("apt_f", "AB", count) < 0)
    FAIL("a large record is not contiguous");
  if (count['A'] != NBIG || count['B'] != NBIG)
    FAIL("wrong number of records");
  unlink("apt_f");
}

// Test 2: one process appends large records while another appends
// many small ones.
static void
big_small(void)
{
  static int count[256];
  memset(count, 0, sizeof(count));
  fresh("apt_f");
  if (fork() == 0)
    appender("apt_f", NBIG, BIGSZ, 'L');
  if (fork() == 0)
    appender("apt_f", NSMALL, SMALLSZ, 's');
  if (waitall(2))
    FAIL("an appender's write failed");
  if (check("apt_f", "L", count) < 0)
    FAIL("a large record is not contiguous");
  if (count['L'] != NBIG || count['s'] != NSMALL)
    FAIL("wrong number of records");
  unlink("apt_f");
}

// Test 3: large appends while ordinary (non-append) writers overwrite
// the start of the same file. Must finish (no deadlock).
static void
big_ordinary(void)
{
  fresh("apt_f");
  if (fork() == 0)
    appender("apt_f", NBIG, BIGSZ, 'A');
  if (fork() == 0)
    appender("apt_f", NBIG, BIGSZ, 'B');
  for (int c = 0; c < 2; c++) {
    if (fork() == 0) {
      char rec[64];
      memset(rec, 'w', sizeof(rec));
      for (int i = 0; i < 200; i++) {
        int fd = open("apt_f", O_WRONLY);   // ordinary writer, offset 0
        if (fd < 0 || write(fd, rec, sizeof(rec)) != sizeof(rec))
          exit(1);
        close(fd);
      }
      exit(0);
    }
  }
  if (waitall(4))
    FAIL("a writer failed");
  struct stat st;
  if (stat("apt_f", &st) < 0 || st.size != 2 * NBIG * BIGSZ)
    FAIL("wrong file size");
  unlink("apt_f");
}

struct test {
  void (*f)(void);
  char *name;
} tests[] = {
  {big_big, "big_big"},
  {big_small, "big_small"},
  {big_ordinary, "big_ordinary"},
  {0, 0},
};

int
main(int argc, char *argv[])
{
  char *prefix = argc > 1 ? argv[1] : "";
  int ran = 0;
  for (struct test *t = tests; t->name; t++) {
    char *a = t->name, *b = prefix;
    while (*b && *a == *b) { a++; b++; }
    if (*b)
      continue;
    int before = failures;
    curtest = t->name;
    printf("test %s: ", t->name);
    t->f();
    if (failures == before)
      printf("OK\n");
    ran++;
  }
  if (failures == 0)
    printf("appendtest: ALL %d TESTS PASSED\n", ran);
  else
    printf("appendtest: %d FAILURE(S)\n", failures);
  exit(failures != 0);
}
