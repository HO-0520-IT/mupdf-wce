/* errno storage for Windows CE.
 *
 * The cegcc runtime ships <errno.h> but its coredll import library exports no
 * _errno() (nor an errno data symbol), so every reference to errno in MuPDF
 * ends up as an undefined symbol at link time. This TU supplies the storage
 * the replacement <errno.h> macros point at. Compile it into libmupdf.a so any
 * application linking the library gets a resolvable errno.
 */
#include <errno.h>

static int ce_errno_storage;

int *__cdecl _errno(void)
{
	return &ce_errno_storage;
}
