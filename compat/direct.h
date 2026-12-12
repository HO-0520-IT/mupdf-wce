/* Replacement <direct.h> for arm-mingw32ce: the sysroot header does
 * "#ifdef __COREDLL__ # include_next <direct.h>", which cannot resolve.
 * All the declarations MuPDF needs (mkdir/_mkdir, getcwd, chdir) live in
 * <io.h> anyway, so forward there. */
#ifndef _CEFIX_DIRECT_H
#define _CEFIX_DIRECT_H
#define _DIRECT_H_
#include <io.h>
#endif
