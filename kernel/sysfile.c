//
// File-system system calls.
// Mostly argument checking, since we don't trust
// user code, and calls into file.c and fs.c.
//

#include "types.h"
#include "riscv.h"
#include "defs.h"
#include "param.h"
#include "stat.h"
#include "spinlock.h"
#include "proc.h"
#include "fs.h"
#include "sleeplock.h"
#include "file.h"
#include "fcntl.h"

// Fetch the nth word-sized system call argument as a file descriptor
// and return both the descriptor and the corresponding struct file.
static int
argfd(int n, int *pfd, struct file **pf)
{
  int fd;
  struct file *f;

  argint(n, &fd);
  if (fd < 0 || fd >= NOFILE || (f = myproc()->ofile[fd]) == 0)
    return -1;
  if (pfd)
    *pfd = fd;
  if (pf)
    *pf = f;
  return 0;
}

// Allocate a file descriptor for the given file.
// Takes over file reference from caller on success.
static int
fdalloc(struct file *f)
{
  int fd;
  struct proc *p = myproc();

  for (fd = 0; fd < NOFILE; fd++) {
    if (p->ofile[fd] == 0) {
      p->ofile[fd] = f;
      return fd;
    }
  }
  return -1;
}

uint64
sys_dup(void)
{
  struct file *f;
  int fd;

  if (argfd(0, 0, &f) < 0)
    return -1;
  if ((fd = fdalloc(f)) < 0)
    return -1;
  filedup(f);
  return fd;
}

uint64
sys_read(void)
{
  struct file *f;
  int n;
  uint64 p;

  argaddr(1, &p);
  argint(2, &n);
  if (argfd(0, 0, &f) < 0)
    return -1;
  return fileread(f, p, n);
}

uint64
sys_write(void)
{
  struct file *f;
  int n;
  uint64 p;

  argaddr(1, &p);
  argint(2, &n);
  if (argfd(0, 0, &f) < 0)
    return -1;

  return filewrite(f, p, n);
}

uint64
sys_close(void)
{
  int fd;
  struct file *f;

  if (argfd(0, &fd, &f) < 0)
    return -1;
  myproc()->ofile[fd] = 0;
  fileclose(f);
  return 0;
}

uint64
sys_fstat(void)
{
  struct file *f;
  uint64 st; // user pointer to struct stat

  argaddr(1, &st);
  if (argfd(0, 0, &f) < 0)
    return -1;
  return filestat(f, st);
}

// Create the path new as a link to the same inode as old.
uint64
sys_link(void)
{
  char name[DIRSIZ], new[MAXPATH], old[MAXPATH];
  struct inode *dp, *ip;

  if (argstr(0, old, MAXPATH) < 0 || argstr(1, new, MAXPATH) < 0)
    return -1;

  begin_op();
  if ((ip = namei(old)) == 0) {
    end_op();
    return -1;
  }

  ilock(ip);
  if (ip->type == T_DIR) {
    iunlockput(ip);
    end_op();
    return -1;
  }

  if (ip->nlink >= NLINK_MAX) {
    iunlockput(ip);
    end_op();
    return -1;
  }

  ip->nlink++;
  iupdate(ip);
  iunlock(ip);

  if ((dp = nameiparent(new, name)) == 0)
    goto bad;
  ilock(dp);
  // dp may have been unlinked while we resolved it; linking into an
  // orphaned directory leaks ip (itrunc discards the record without
  // dropping ip->nlink).  create() has the same guard.
  if (dp->nlink == 0) {
    iunlockput(dp);
    goto bad;
  }
  if (dp->dev != ip->dev || dirlink(dp, name, ip->inum) < 0) {
    iunlockput(dp);
    goto bad;
  }
  iunlockput(dp);
  iput(ip);

  end_op();

  return 0;

bad:
  ilock(ip);
  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);
  end_op();
  return -1;
}

// Is the directory dp empty except for "." and ".." ?
static int
isdirempty(struct inode *dp)
{
  int off;
  struct dirent de;

  for (off = 2 * sizeof(de); off < dp->size; off += sizeof(de)) {
    if (readi(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
      panic("isdirempty: readi");
    if (de.inum != 0)
      return 0;
  }
  return 1;
}

uint64
sys_unlink(void)
{
  struct inode *ip, *dp;
  struct dirent de;
  char name[DIRSIZ], path[MAXPATH];
  uint off;

  if (argstr(0, path, MAXPATH) < 0)
    return -1;

  begin_op();
  if ((dp = nameiparent(path, name)) == 0) {
    end_op();
    return -1;
  }

  ilock(dp);

  // Cannot unlink "." or "..".
  if (namecmp(name, ".") == 0 || namecmp(name, "..") == 0)
    goto bad;

  if ((ip = dirlookup(dp, name, &off)) == 0)
    goto bad;
  ilock(ip);

  if (ip->nlink < 1)
    panic("unlink: nlink < 1");
  if (ip->type == T_DIR && !isdirempty(ip)) {
    iunlockput(ip);
    goto bad;
  }

  memset(&de, 0, sizeof(de));
  if (writei(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
    panic("unlink: writei");
  if (ip->type == T_DIR) {
    dp->nlink--;
    iupdate(dp);
  }
  iunlockput(dp);

  ip->nlink--;
  iupdate(ip);
  iunlockput(ip);

  end_op();

  return 0;

bad:
  iunlockput(dp);
  end_op();
  return -1;
}

static struct inode *
create(char *path, short type, short major, short minor)
{
  struct inode *ip, *dp;
  char name[DIRSIZ];

  if ((dp = nameiparent(path, name)) == 0)
    return 0;

  ilock(dp);

  if (dp->nlink == 0) {
    iunlockput(dp);
    return 0;
  }

  // a new directory's ".." would push dp->nlink past its maximum
  if (type == T_DIR && dp->nlink >= NLINK_MAX) {
    iunlockput(dp);
    return 0;
  }

  if ((ip = dirlookup(dp, name, 0)) != 0) {
    iunlockput(dp);
    ilock(ip);
    if (type == T_FILE && (ip->type == T_FILE || ip->type == T_DEVICE))
      return ip;
    iunlockput(ip);
    return 0;
  }

  if ((ip = ialloc(dp->dev, type)) == 0) {
    iunlockput(dp);
    return 0;
  }

  ilock(ip);
  ip->major = major;
  ip->minor = minor;
  ip->nlink = 1;
  iupdate(ip);

  if (type == T_DIR) { // Create . and .. entries.
    // No ip->nlink++ for ".": avoid cyclic ref count.
    if (dirlink(ip, ".", ip->inum) < 0 || dirlink(ip, "..", dp->inum) < 0)
      goto fail;
  }

  if (dirlink(dp, name, ip->inum) < 0)
    goto fail;

  if (type == T_DIR) {
    // now that success is guaranteed:
    dp->nlink++; // for ".."
    iupdate(dp);
  }

  iunlockput(dp);

  return ip;

fail:
  // something went wrong. de-allocate ip.
  ip->nlink = 0;
  iupdate(ip);
  iunlockput(ip);
  iunlockput(dp);
  return 0;
}

uint64
sys_open(void)
{
  char path[MAXPATH];
  int fd, omode;
  struct file *f;
  struct inode *ip;
  int n;

  argint(1, &omode);
  if ((n = argstr(0, path, MAXPATH)) < 0)
    return -1;

  begin_op();

  if (omode & O_CREATE) {
    ip = create(path, T_FILE, 0, 0);
    if (ip == 0) {
      end_op();
      return -1;
    }
  } else {
    if ((ip = namei(path)) == 0) {
      end_op();
      return -1;
    }
    ilock(ip);
    if (ip->type == T_DIR && omode != O_RDONLY) {
      iunlockput(ip);
      end_op();
      return -1;
    }
  }

  if (ip->type == T_DEVICE && (ip->major < 0 || ip->major >= NDEV)) {
    iunlockput(ip);
    end_op();
    return -1;
  }

  if ((f = filealloc()) == 0 || (fd = fdalloc(f)) < 0) {
    if (f)
      fileclose(f);
    iunlockput(ip);
    end_op();
    return -1;
  }

  if (ip->type == T_DEVICE) {
    f->type = FD_DEVICE;
    f->major = ip->major;
  } else {
    f->type = FD_INODE;
    f->off = 0;
  }
  f->ip = ip;
  f->readable = !(omode & O_WRONLY);
  f->writable = (omode & O_WRONLY) || (omode & O_RDWR);
  f->append = (omode & O_APPEND) != 0;

  if ((omode & O_TRUNC) && ip->type == T_FILE) {
    itrunc(ip);
  }

  iunlock(ip);
  end_op();

  return fd;
}

uint64
sys_mkdir(void)
{
  char path[MAXPATH];
  struct inode *ip;

  begin_op();
  if (argstr(0, path, MAXPATH) < 0 || (ip = create(path, T_DIR, 0, 0)) == 0) {
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

uint64
sys_mknod(void)
{
  struct inode *ip;
  char path[MAXPATH];
  int major, minor;

  begin_op();
  argint(1, &major);
  argint(2, &minor);
  if ((argstr(0, path, MAXPATH)) < 0 ||
      (ip = create(path, T_DEVICE, major, minor)) == 0) {
    end_op();
    return -1;
  }
  iunlockput(ip);
  end_op();
  return 0;
}

uint64
sys_chdir(void)
{
  char path[MAXPATH];
  struct inode *ip;
  struct proc *p = myproc();

  begin_op();
  if (argstr(0, path, MAXPATH) < 0 || (ip = namei(path)) == 0) {
    end_op();
    return -1;
  }
  ilock(ip);
  if (ip->type != T_DIR) {
    iunlockput(ip);
    end_op();
    return -1;
  }
  iunlock(ip);
  iput(p->cwd);
  end_op();
  p->cwd = ip;
  return 0;
}

uint64
sys_exec(void)
{
  char path[MAXPATH], *argv[MAXARG];
  int i;
  uint64 uargv, uarg;

  argaddr(1, &uargv);
  if (argstr(0, path, MAXPATH) < 0) {
    return -1;
  }
  memset(argv, 0, sizeof(argv));
  for (i = 0;; i++) {
    if (i >= NELEM(argv)) {
      goto bad;
    }
    if (fetchaddr(uargv + sizeof(uint64) * i, (uint64 *)&uarg) < 0) {
      goto bad;
    }
    if (uarg == 0) {
      argv[i] = 0;
      break;
    }
    argv[i] = kalloc();
    if (argv[i] == 0)
      goto bad;
    if (fetchstr(uarg, argv[i], PGSIZE) < 0)
      goto bad;
  }

  int ret = kexec(path, argv);

  for (i = 0; i < NELEM(argv) && argv[i] != 0; i++)
    kfree(argv[i]);

  return ret;

bad:
  for (i = 0; i < NELEM(argv) && argv[i] != 0; i++)
    kfree(argv[i]);
  return -1;
}

uint64
sys_pipe(void)
{
  uint64 fdarray; // user pointer to array of two integers
  struct file *rf, *wf;
  int fd0, fd1;
  struct proc *p = myproc();

  argaddr(0, &fdarray);
  if (pipealloc(&rf, &wf) < 0)
    return -1;
  fd0 = -1;
  if ((fd0 = fdalloc(rf)) < 0 || (fd1 = fdalloc(wf)) < 0) {
    if (fd0 >= 0)
      p->ofile[fd0] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  if (copyout(p->pagetable, p->sz, fdarray, (char *)&fd0, sizeof(fd0)) < 0 ||
      copyout(p->pagetable, p->sz, fdarray + sizeof(fd0), (char *)&fd1,
              sizeof(fd1)) < 0) {
    p->ofile[fd0] = 0;
    p->ofile[fd1] = 0;
    fileclose(rf);
    fileclose(wf);
    return -1;
  }
  return 0;
}

// ---------------------------------------------------------------- rename
//
// rename(old, new) moves the name old to new in ONE log transaction.
//
// Lock-ordering rule (the same rule create, unlink and namex follow):
//   an inode is locked only after its ancestors, never the reverse.
//   - Every other file-system path holds at most a parent and its child
//     (create, unlink) or one directory at a time (namex), always taking
//     the parent first.
//   - rename takes the global renamelock first.  Only rename changes which
//     directory is the parent of a directory, so while we hold it the shape
//     of the directory tree cannot change, and two renames can never run
//     at the same time (no deadlock between renames, no cycle built by two
//     renames together).
//   - The two parents are locked ancestor first.  If neither is an
//     ancestor of the other, the order does not matter: no other path
//     holds one of them while waiting for the other.
//   - The children (source and target) are locked last.  Before locking
//     anything we reject the cases where a child would be an ancestor of
//     the other parent (moving a directory into its own subtree, or a
//     target that is an ancestor of the source), so every lock is still
//     taken in ancestor-before-descendant order.

struct sleeplock renamelock;

void
renameinit(void)
{
  initsleeplock(&renamelock, "rename");
}

// Return 1 if directory a is d itself or an ancestor of d.
// Walks ".." entries from d toward the root, locking ONE inode at a
// time, so the caller must hold no inode locks.  The caller holds
// renamelock, so no ".." entry can change during the walk.
static int
isancestor(struct inode *a, struct inode *d)
{
  struct inode *cur, *next;

  cur = idup(d);
  for (;;) {
    if (cur == a) {
      iput(cur);
      return 1;
    }
    if (cur->inum == ROOTINO) {
      iput(cur);
      return 0;
    }
    ilock(cur);
    next = dirlookup(cur, "..", 0);
    iunlockput(cur);
    if (next == 0)
      return 0;
    cur = next;
  }
}

// Write directory entry (name, inum) at offset off of directory dp.
static int
writedirent(struct inode *dp, uint off, char *name, uint inum)
{
  struct dirent de;

  memset(&de, 0, sizeof(de));
  if (name)
    strncpy(de.name, name, DIRSIZ);
  de.inum = inum;
  if (writei(dp, 0, (uint64)&de, off, sizeof(de)) != sizeof(de))
    return -1;
  return 0;
}

uint64
sys_rename(void)
{
  char old[MAXPATH], new[MAXPATH], oname[DIRSIZ], nname[DIRSIZ];
  struct inode *odp = 0, *ndp = 0, *ip = 0, *tp = 0, *ip2, *tp2, *dd;
  uint ooff, noff, ddoff;
  int r = -1, isdir, ndpfirst, nlocked = 0;

  if (argstr(0, old, MAXPATH) < 0 || argstr(1, new, MAXPATH) < 0)
    return -1;

  begin_op();                   // ONE transaction for the whole rename
  acquiresleep(&renamelock);    // tree shape is frozen until we release it

  if ((odp = nameiparent(old, oname)) == 0 ||
      (ndp = nameiparent(new, nname)) == 0)
    goto out;
  if (namecmp(oname, ".") == 0 || namecmp(oname, "..") == 0 ||
      namecmp(nname, ".") == 0 || namecmp(nname, "..") == 0)
    goto out;
  if (odp->dev != ndp->dev)
    goto out;

retry:
  // ---- Phase 1: look up and check, holding one inode lock at a time ----
  ilock(odp);
  ip = dirlookup(odp, oname, 0);
  iunlock(odp);
  if (ip == 0)
    goto out;                   // old doesn't exist
  ilock(ndp);
  tp = dirlookup(ndp, nname, 0);
  iunlock(ndp);

  if (tp == ip) {               // same name, or two hard links: no-op
    r = 0;
    goto out;
  }

  ilock(ip);
  isdir = (ip->type == T_DIR);
  iunlock(ip);
  if (tp) {
    ilock(tp);
    int tdir = (tp->type == T_DIR);
    iunlock(tp);
    if (tdir != isdir)
      goto out;                 // file <-> directory
    // A target directory that is odp or an ancestor of odp is not
    // empty, and locking it after odp would break the lock order.
    if (tdir && isancestor(tp, odp))
      goto out;
  }
  // Moving a directory into its own subtree would cut off a cycle.
  if (isdir && isancestor(ip, ndp))
    goto out;
  ndpfirst = (odp != ndp && isancestor(ndp, odp));

  // ---- Phase 2: lock ancestor-first, then repeat the lookups ----
  if (odp == ndp) {
    ilock(odp);
  } else if (ndpfirst) {
    ilock(ndp);
    ilock(odp);
  } else {
    ilock(odp);
    ilock(ndp);
  }
  nlocked = 1;

  if (odp->nlink == 0 || ndp->nlink == 0)
    goto out;                   // a parent was removed
  ip2 = dirlookup(odp, oname, &ooff);
  tp2 = dirlookup(ndp, nname, &noff);
  if (ip2 != ip || tp2 != tp) {
    // An unlink or create changed one of the names between the phases.
    // Drop everything and check again.
    if (ip2) iput(ip2);
    if (tp2) iput(tp2);
    if (odp != ndp) iunlock(ndp);
    iunlock(odp);
    nlocked = 0;
    iput(ip);
    if (tp) iput(tp);
    ip = tp = 0;
    goto retry;
  }
  iput(ip2);                    // same inodes: drop the extra references
  if (tp2) iput(tp2);

  ilock(ip);
  if (tp)
    ilock(tp);
  nlocked = 2;

  if (tp && tp->type == T_DIR && !isdirempty(tp))
    goto out;                   // can't replace a non-empty directory
  if (isdir && odp != ndp && !tp && ndp->nlink >= NLINK_MAX)
    goto out;                   // ndp would get one more ".." link
  if (isdir && odp != ndp) {
    if ((dd = dirlookup(ip, "..", &ddoff)) == 0)
      goto out;
    iput(dd);
  }

  // ---- Phase 3: modify.  Every check has passed. ----
  // Add the new name first: dirlink (out of disk space) is the only step
  // that can fail, and at that point nothing has been changed yet.
  if (tp == 0) {
    if (dirlink(ndp, nname, ip->inum) < 0)
      goto out;
  } else {
    // Overwrite the target entry in place: "new" never disappears.
    if (writedirent(ndp, noff, nname, ip->inum) < 0)
      panic("rename: overwrite");
  }
  if (writedirent(odp, ooff, 0, 0) < 0)     // remove the old name
    panic("rename: remove");

  if (isdir && odp != ndp) {
    // The moved directory's ".." now names its new parent.
    if (writedirent(ip, ddoff, "..", ndp->inum) < 0)
      panic("rename: ..");
    odp->nlink--;
    iupdate(odp);
    ndp->nlink++;
    iupdate(ndp);
  }
  if (tp) {
    tp->nlink--;                // the replaced inode loses its name
    iupdate(tp);
    if (tp->type == T_DIR) {    // and an empty directory's ".." goes too
      ndp->nlink--;
      iupdate(ndp);
    }
  }
  // ip->nlink does not change: one name removed, one name added.
  r = 0;

out:
  if (nlocked == 2) {
    if (tp) iunlock(tp);
    iunlock(ip);
  }
  if (nlocked >= 1) {
    if (odp != ndp) iunlock(ndp);
    iunlock(odp);
  }
  // iput(tp) may free the replaced inode; that happens inside this
  // transaction too.
  if (tp) iput(tp);
  if (ip) iput(ip);
  if (ndp) iput(ndp);
  if (odp) iput(odp);
  releasesleep(&renamelock);
  end_op();
  return r;
}
