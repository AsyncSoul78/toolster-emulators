/* Reads a ROM image built into the core. */
#include <libspectrum.h>
#include <compat.h>
#include <utils.h>
int zx_builtin(const char *name, unsigned char *to, int max)
{
   utils_file f;
   compat_fd fd = compat_file_open(name, 0);
   int bad;
   if (fd == COMPAT_FILE_OPEN_FAILED) return 0;
   f.buffer = to; f.length = max;
   bad = compat_file_read(fd, &f);
   compat_file_close(fd);
   return !bad;
}
