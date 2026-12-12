/*
 * ce_shim.c - Windows CE / cegcc-9.3.0 runtime gaps needed to link MuPDF.
 *
 * The arm-mingw32ce sysroot ships a coredll import library that is missing a
 * number of msvcrt/glibc functions MuPDF 1.28.6 relies on. Windows CE itself
 * has no _wstat/_wunlink/_fseeki64/ptrdiff_t-style CRT at all, so these are
 * genuine porting glue, implemented on top of the coredll API that does exist.
 *
 * Everything here is compiled into libmupdf.a (compat/build in build-ce.sh) so
 * applications only have to link -lcoredll.
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>
#include <sys/stat.h>

/* ------------------------------------------------------------------ */
/* strerror: CE has no strerror() and no sys_errlist.                  */
/* ------------------------------------------------------------------ */
char *strerror(int errnum)
{
	static char buf[32];
	switch (errnum)
	{
	case 0: return (char *)"No error";
	case EPERM: return (char *)"Operation not permitted";
	case ENOENT: return (char *)"No such file or directory";
	case EINTR: return (char *)"Interrupted function call";
	case EIO: return (char *)"I/O error";
	case EBADF: return (char *)"Bad file descriptor";
	case EAGAIN: return (char *)"Resource temporarily unavailable";
	case ENOMEM: return (char *)"Not enough memory";
	case EACCES: return (char *)"Permission denied";
	case EFAULT: return (char *)"Bad address";
	case EBUSY: return (char *)"Device or resource busy";
	case EEXIST: return (char *)"File exists";
	case ENODEV: return (char *)"No such device";
	case ENOTDIR: return (char *)"Not a directory";
	case EISDIR: return (char *)"Is a directory";
	case EINVAL: return (char *)"Invalid argument";
	case EMFILE: return (char *)"Too many open files";
	case EFBIG: return (char *)"File too large";
	case ENOSPC: return (char *)"No space left on device";
	case EROFS: return (char *)"Read-only file system";
	case EPIPE: return (char *)"Broken pipe";
	case EDOM: return (char *)"Math argument out of domain";
	case ERANGE: return (char *)"Result out of range";
	case ENOSYS: return (char *)"Function not implemented";
	case ENOTEMPTY: return (char *)"Directory not empty";
	case EILSEQ: return (char *)"Illegal byte sequence";
	default:
		sprintf(buf, "Unknown error %d", errnum);
		return buf;
	}
}

size_t strnlen(const char *s, size_t maxlen)
{
	size_t n = 0;
	while (n < maxlen && s[n])
		++n;
	return n;
}

/* ------------------------------------------------------------------ */
/* tmpnam: used by fz_tempfile()/PDF repair temp files.               */
/* ------------------------------------------------------------------ */
char *tmpnam(char *buf)
{
	static char internal[64];
	static unsigned counter;
	if (!buf)
		buf = internal;
	sprintf(buf, "\\temp\\mupdf%05u.tmp", (counter++) & 0xffff);
	return buf;
}

/* ------------------------------------------------------------------ */
/* Wide char file helpers. CE only has the Win32 wide API.            */
/* ------------------------------------------------------------------ */
static void fill_stat(struct _stat *st, const WIN32_FIND_DATAW *fd)
{
	memset(st, 0, sizeof *st);
	st->st_mode = (fd->dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? _S_IFDIR : _S_IFREG;
	st->st_size = (long)fd->nFileSizeLow;
	/* days between 1601 and 1970 */
	st->st_mtime = (long)((*(const unsigned long long *)&fd->ftLastWriteTime) / 10000000ULL
		- 11644473600ULL);
}

int _wstat(const wchar_t *path, struct _stat *st)
{
	WIN32_FIND_DATAW fd;
	HANDLE h;
	if (!path || !st)
	{
		errno = EINVAL;
		return -1;
	}
	h = FindFirstFileW(path, &fd);
	if (h == INVALID_HANDLE_VALUE)
	{
		errno = ENOENT;
		return -1;
	}
	FindClose(h);
	fill_stat(st, &fd);
	return 0;
}

int _wunlink(const wchar_t *path)
{
	if (!DeleteFileW(path))
	{
		errno = ENOENT;
		return -1;
	}
	return 0;
}

int _wremove(const wchar_t *path)
{
	if (DeleteFileW(path))
		return 0;
	if (RemoveDirectoryW(path))
		return 0;
	errno = ENOENT;
	return -1;
}

int _wmkdir(const wchar_t *path)
{
	if (CreateDirectoryW(path, NULL))
		return 0;
	if (GetLastError() == ERROR_ALREADY_EXISTS)
		return 0;
	errno = EACCES;
	return -1;
}

/* ------------------------------------------------------------------ */
/* 64-bit stdio positioning. CE's long is 32 bit; PDF files on a       */
/* device are far below 2 GiB, so clamp with LP64-correct behaviour    */
/* for that range and report EOVERFLOW beyond it.                      */
/* ------------------------------------------------------------------ */
long long _ftelli64(FILE *f)
{
	return (long long)ftell(f);
}

int _fseeki64(FILE *f, long long offset, int whence)
{
	if (offset > 0x7fffffffLL || offset < -0x7fffffffLL)
	{
		errno = EFBIG; /* CE's <errno.h> has no EOVERFLOW */
		return -1;
	}
	return fseek(f, (long)offset, whence);
}

/* fz_truncate_output(): cegcc's CRT has no chsize. CE file descriptors are
 * coredll HANDLEs, so go straight to the Win32 API. */
int _chsize_s(int fd, long long size)
{
	HANDLE h = (HANDLE)fd;
	LONG high = (LONG)(size >> 32);
	SetFilePointer(h, (LONG)(size & 0xffffffff), &high, FILE_BEGIN);
	if (!SetEndOfFile(h))
	{
		errno = EIO;
		return -1;
	}
	return 0;
}

/* remove() is missing from the CE import library as well. */
static void ansi_to_wide(const char *s, wchar_t *w, int n)
{
	int i;
	for (i = 0; i < n - 1 && s[i]; ++i)
		w[i] = (wchar_t)(unsigned char)s[i];
	w[i] = 0;
}

int remove(const char *path)
{
	wchar_t w[260];
	if (!path)
	{
		errno = EINVAL;
		return -1;
	}
	ansi_to_wide(path, w, 260);
	if (DeleteFileW(w))
		return 0;
	if (RemoveDirectoryW(w))
		return 0;
	errno = ENOENT;
	return -1;
}

/* ------------------------------------------------------------------ */
/* time / misc Win32 gaps in the cegcc import libraries.               */
/* ------------------------------------------------------------------ */
void GetSystemTimeAsFileTime(LPFILETIME ft)
{
	SYSTEMTIME st;
	GetSystemTime(&st);
	SystemTimeToFileTime(&st, ft);
}

void OutputDebugStringA(const char *s)
{
	wchar_t w[256];
	int i;
	if (!s)
		return;
	for (i = 0; i < 255 && s[i]; ++i)
		w[i] = (wchar_t)(unsigned char)s[i];
	w[i] = 0;
	OutputDebugStringW(w);
}

DWORD GetFullPathNameW(const wchar_t *name, DWORD len, wchar_t *buf, wchar_t **filepart)
{
	size_t n;
	if (!name || !buf || len == 0)
		return 0;
	n = wcslen(name);
	if (n + 1 > len)
		return (DWORD)(n + 1);
	memcpy(buf, name, (n + 1) * sizeof(wchar_t));
	if (filepart)
	{
		wchar_t *p = buf + n;
		while (p > buf && p[-1] != '\\')
			--p;
		*filepart = p;
	}
	return (DWORD)n;
}

/* random.c wants CryptAcquireContextA; the import lib only has the W entry
 * point and CE's provider set is not guaranteed. Returning failure makes
 * MuPDF use its GetSystemTime/rand() fallback. */
BOOL CryptAcquireContextA(void **prov, const char *container, const char *provider,
	DWORD type, DWORD flags)
{
	(void)prov; (void)container; (void)provider; (void)type; (void)flags;
	return FALSE;
}

/* _mkgmtime: UTC struct tm -> time_t. */
time_t _mkgmtime(struct tm *tm)
{
	SYSTEMTIME st;
	FILETIME ft;
	unsigned long long t;
	if (!tm)
		return (time_t)-1;
	memset(&st, 0, sizeof st);
	st.wYear = (WORD)(tm->tm_year + 1900);
	st.wMonth = (WORD)(tm->tm_mon + 1);
	st.wDay = (WORD)tm->tm_mday;
	st.wHour = (WORD)tm->tm_hour;
	st.wMinute = (WORD)tm->tm_min;
	st.wSecond = (WORD)tm->tm_sec;
	if (!SystemTimeToFileTime(&st, &ft))
		return (time_t)-1;
	t = *(const unsigned long long *)&ft;
	return (time_t)(t / 10000000ULL - 11644473600ULL);
}
