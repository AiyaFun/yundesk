/*
 * pipe2() first appeared in macOS 27's libSystem. The MiniRTC dependencies
 * (GLib in particular) are configured on the build host, find pipe2 there and
 * call it unconditionally, so a binary built on macOS 27 imports _pipe2 and
 * dyld aborts at launch on macOS 14-26 ("Symbol not found: _pipe2").
 *
 * Defining pipe2 inside the executable makes the static linker bind every
 * reference to this copy instead of importing it from libSystem. It uses the
 * same pipe() + fcntl() fallback GLib uses where pipe2 is unavailable.
 */

#include <errno.h>
#include <fcntl.h>
#include <unistd.h>

int pipe2(int fds[2], int flags) {
  if ((flags & ~(O_CLOEXEC | O_NONBLOCK)) != 0) {
    errno = EINVAL;
    return -1;
  }
  int local[2];
  if (pipe(local) != 0) {
    return -1;
  }
  for (int i = 0; i < 2; ++i) {
    if ((flags & O_CLOEXEC) != 0 && fcntl(local[i], F_SETFD, FD_CLOEXEC) != 0) {
      goto fail;
    }
    if ((flags & O_NONBLOCK) != 0) {
      int status = fcntl(local[i], F_GETFL);
      if (status < 0 || fcntl(local[i], F_SETFL, status | O_NONBLOCK) != 0) {
        goto fail;
      }
    }
  }
  fds[0] = local[0];
  fds[1] = local[1];
  return 0;

fail: {
  int saved = errno;
  close(local[0]);
  close(local[1]);
  errno = saved;
  return -1;
}
}
