/* Replacement <errno.h> for arm-mingw32ce (GCC 9.3.0 / mingw32ce runtime).
 *
 * Why: /usr/arm-mingw32ce/include/errno.h starts with
 *     #ifdef __COREDLL__   # include_next <errno.h>   #else ...
 * __COREDLL__ is defined by the cegcc runtime for every TU, so the header
 * tries to include_next itself, there is no such file, and the include fails
 * (or, when it "succeeds", errno/_ERRNO_H_ are never defined).
 * Undefining __COREDLL__ globally is not an option (stdlib.h then loses the
 * _atoi64 prototype and C++ breaks), so we put this complete replacement
 * first on the include path with -I.
 *
 * Contents are the effective part of the mingw-runtime errno.h (public
 * domain), with the __COREDLL__/include_next dance removed.
 */
#ifndef _CEFIX_ERRNO_H
#define _CEFIX_ERRNO_H

/* Keep the sysroot header's guard defined so that it never gets pulled in
 * again through some other include chain. */
#define _ERRNO_H_

#include <_mingw.h>

#define EPERM		1
#define ENOFILE		2
#define ENOENT		2
#define ESRCH		3
#define EINTR		4
#define EIO		5
#define ENXIO		6
#define E2BIG		7
#define ENOEXEC		8
#define EBADF		9
#define ECHILD		10
#define EAGAIN		11
#define ENOMEM		12
#define EACCES		13
#define EFAULT		14
#define EBUSY		16
#define EEXIST		17
#define EXDEV		18
#define ENODEV		19
#define ENOTDIR		20
#define EISDIR		21
#define EINVAL		22
#define ENFILE		23
#define EMFILE		24
#define ENOTTY		25
#define EFBIG		27
#define ENOSPC		28
#define ESPIPE		29
#define EROFS		30
#define EMLINK		31
#define EPIPE		32
#define EDOM		33
#define ERANGE		34
#define EDEADLOCK	36
#define EDEADLK		36
#define ENAMETOOLONG	38
#define ENOLCK		39
#define ENOSYS		40
#define ENOTEMPTY	41
#define EILSEQ		42

#ifndef RC_INVOKED

#ifdef __cplusplus
extern "C" {
#endif

_CRTIMP int* __cdecl __MINGW_NOTHROW _errno(void);
#define errno (*_errno())

#ifdef __cplusplus
}
#endif

#endif /* Not RC_INVOKED */

#endif /* _CEFIX_ERRNO_H */
