/* Exercise the patched writer on a real temporary file. */
#define _POSIX_C_SOURCE 200809L
#include <assert.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifndef O_BINARY
#define O_BINARY 0
#endif

#define MAX_INI_BUFFER_SIZE 8192
#define NDIS_STATUS_SUCCESS 0
#define NDIS_STATUS_FAILURE 1
typedef int INT;
typedef char CHAR;
typedef struct { int fd, Status; } RTMP_OS_FD_EXT;
static int limit = MAX_INI_BUFFER_SIZE, fail_close;

static RTMP_OS_FD_EXT os_file_open(char *name, int flags, int mode)
{
	int fd = open(name, flags | O_BINARY, 0600);
	return (RTMP_OS_FD_EXT){fd, fd < 0};
}

static int os_file_write(RTMP_OS_FD_EXT file, char *buf, int len)
{
	if (limit <= 0)
		return limit;
	return write(file.fd, buf, len > limit ? limit : len);
}

static int os_file_close(RTMP_OS_FD_EXT file)
{
	return close(file.fd) || fail_close;
}

#include "profile.h"

int main(void)
{
	char name[] = "DBDC_card0.dat";
	char old[MAX_INI_BUFFER_SIZE], copy[MAX_INI_BUFFER_SIZE];
	char profile[] = "Default\nChannel=11;149\nRRMEnable=1;1;1;1\n";
	memset(old, 'A', sizeof(old));
	old[7844] = '\0';
	assert(multi_profile_write(name, old) == NDIS_STATUS_SUCCESS);
	limit = 7;
	assert(multi_profile_write(name, profile) == NDIS_STATUS_SUCCESS);
	old[7844] = 'A';
	assert(multi_profile_write(name, old) == NDIS_STATUS_FAILURE);
	assert(multi_profile_write(name, NULL) == NDIS_STATUS_FAILURE);
	assert(multi_profile_write(name, "") == NDIS_STATUS_FAILURE);
	FILE *fp = fopen(name, "rb");
	assert(fp && fread(copy, 1, sizeof(copy), fp) == sizeof(profile) - 1);
	assert(feof(fp) && !memcmp(copy, profile, sizeof(profile) - 1));
	assert(!fclose(fp));
	assert(multi_profile_write("missing/profile.dat", profile) == NDIS_STATUS_FAILURE);
	limit = 0;
	assert(multi_profile_write(name, profile) == NDIS_STATUS_FAILURE);
	limit = -1;
	assert(multi_profile_write(name, profile) == NDIS_STATUS_FAILURE);
	limit = 7;
	fail_close = 1;
	assert(multi_profile_write(name, profile) == NDIS_STATUS_FAILURE);
	puts("PASS DBDC profile truncation, bounded input, short writes and I/O failure handling");
	return 0;
}
