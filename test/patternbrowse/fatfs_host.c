/*
 * FatFS on the host: the calls the preset manager makes, on a folder that holds a copy of an SD
 * card (environment SDROOT). Names are matched case-insensitively like FAT; new files and folders
 * get upper-case names like the card's 8.3 names.
 *
 * SPDX-License-Identifier: GPL-3.0-only
 */
#define _GNU_SOURCE		//(FNM_CASEFOLD)
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
//(POSIX has a DIR too: FatFS's is FF_DIR in this file)
#define DIR FF_DIR
#include "ff.h"
#undef DIR

static char cwd[512] = "/";		//card path of the current folder ("/", "/PROJ00")

static const char* root(void)
{
	const char* r = getenv("SDROOT");
	return r ? r : ".";
}
//the host path of a card path: each part matched case-insensitively (a missing last part: upper case)
static int hostPath(const char* path, char* out, size_t outLen)
{
	char card[512];
	if(path[0] == '/')
		snprintf(card, sizeof(card), "%s", path);
	else
		snprintf(card, sizeof(card), "%s/%s", strcmp(cwd, "/") ? cwd : "", path);
	snprintf(out, outLen, "%s", root());
	char* save = NULL;
	char* part = strtok_r(card, "/", &save);
	while(part)
	{
		char* next = strtok_r(NULL, "/", &save);
		if(strcmp(part, ".") == 0) { part = next; continue; }
		DIR* d = opendir(out);
		char found[256] = "";
		if(d)
		{
			struct dirent* e;
			while((e = readdir(d)))
				if(strcasecmp(e->d_name, part) == 0) { snprintf(found, sizeof(found), "%s", e->d_name); break; }
			closedir(d);
		}
		if(!found[0])
		{
			if(next)
				return -1;			//a missing folder on the way
			for(char* c = part; *c; c++) *c = (char)toupper((unsigned char)*c);
			snprintf(found, sizeof(found), "%s", part);
		}
		size_t len = strlen(out);
		snprintf(out + len, outLen - len, "/%s", found);
		part = next;
	}
	return 0;
}

//------------------------------------------------------------------ files
#define MAX_OPEN 8
static struct { FIL* fp; FILE* f; } files[MAX_OPEN];
static FILE** slotOf(FIL* fp, int create)
{
	for(int i = 0; i < MAX_OPEN; i++)
		if(files[i].fp == fp && files[i].f) return &files[i].f;
	if(!create) return NULL;
	for(int i = 0; i < MAX_OPEN; i++)
		if(!files[i].f) { files[i].fp = fp; return &files[i].f; }
	return NULL;
}
FRESULT f_open(FIL* fp, const TCHAR* path, BYTE mode)
{
	char p[1024];
	if(hostPath(path, p, sizeof(p))) return FR_NO_PATH;
	FILE** s = slotOf(fp, 0);
	if(s) { fclose(*s); *s = NULL; }
	struct stat st;
	const int exists = stat(p, &st) == 0;
	FILE* f = NULL;
	if(mode & FA_CREATE_ALWAYS) f = fopen(p, "w+b");
	else if(mode & (FA_OPEN_ALWAYS | FA_CREATE_NEW)) f = exists ? fopen(p, (mode & FA_WRITE) ? "r+b" : "rb") : fopen(p, "w+b");
	else
	{
		if(!exists) return FR_NO_FILE;
		f = fopen(p, (mode & FA_WRITE) ? "r+b" : "rb");
	}
	if(!f) return FR_DENIED;
	s = slotOf(fp, 1);
	if(!s) { fclose(f); return FR_TOO_MANY_OPEN_FILES; }
	*s = f;
	memset(fp, 0, sizeof(*fp));
	fseek(f, 0, SEEK_END);
	fp->obj.objsize = (FSIZE_t)ftell(f);
	fseek(f, 0, SEEK_SET);
	fp->fptr = 0;
	return FR_OK;
}
FRESULT f_close(FIL* fp)
{
	FILE** s = slotOf(fp, 0);
	if(!s) return FR_INVALID_OBJECT;
	fclose(*s);
	*s = NULL;
	return FR_OK;
}
FRESULT f_read(FIL* fp, void* buff, UINT btr, UINT* br)
{
	FILE** s = slotOf(fp, 0);
	*br = 0;
	if(!s) return FR_INVALID_OBJECT;
	*br = (UINT)fread(buff, 1, btr, *s);
	fp->fptr += *br;
	return FR_OK;
}
FRESULT f_write(FIL* fp, const void* buff, UINT btw, UINT* bw)
{
	FILE** s = slotOf(fp, 0);
	*bw = 0;
	if(!s) return FR_INVALID_OBJECT;
	*bw = (UINT)fwrite(buff, 1, btw, *s);
	fp->fptr += *bw;
	if(fp->fptr > fp->obj.objsize) fp->obj.objsize = fp->fptr;
	return FR_OK;
}
FRESULT f_lseek(FIL* fp, FSIZE_t ofs)
{
	FILE** s = slotOf(fp, 0);
	if(!s) return FR_INVALID_OBJECT;
	fseek(*s, (long)ofs, SEEK_SET);
	fp->fptr = ofs;
	return FR_OK;
}
FRESULT f_sync(FIL* fp)
{
	FILE** s = slotOf(fp, 0);
	if(s) fflush(*s);
	return FR_OK;
}
FRESULT f_truncate(FIL* fp)
{
	FILE** s = slotOf(fp, 0);
	if(!s) return FR_INVALID_OBJECT;
	fflush(*s);
	if(ftruncate(fileno(*s), (off_t)fp->fptr)) return FR_DISK_ERR;
	fp->obj.objsize = fp->fptr;
	return FR_OK;
}

//------------------------------------------------------------------ folders
#define MAX_DIRS 4
static struct { FF_DIR* dp; struct dirent** list; int n, pos; char pattern[32]; } dirs[MAX_DIRS];
static int dirSlot(FF_DIR* dp, int create)
{
	for(int i = 0; i < MAX_DIRS; i++) if(dirs[i].dp == dp && dirs[i].list) return i;
	if(!create) return -1;
	for(int i = 0; i < MAX_DIRS; i++) if(!dirs[i].list) { dirs[i].dp = dp; return i; }
	return -1;
}
static char dirHost[MAX_DIRS][1024];		//the host folder of each open DIR (f_readdir's stat)
static int notDot(const struct dirent* e) { return e->d_name[0] != '.'; }
FRESULT f_opendir(FF_DIR* dp, const TCHAR* path)
{
	char p[1024];
	if(hostPath(path, p, sizeof(p))) return FR_NO_PATH;
	struct dirent** list;
	const int n = scandir(p, &list, notDot, alphasort);
	if(n < 0) return FR_NO_PATH;
	const int i = dirSlot(dp, 1);
	if(i < 0) return FR_TOO_MANY_OPEN_FILES;
	dirs[i].list = list ? list : malloc(sizeof(struct dirent*));
	dirs[i].n = n;
	dirs[i].pos = 0;
	dirs[i].pattern[0] = 0;
	snprintf(dirHost[i], sizeof(dirHost[i]), "%s", p);
	return FR_OK;
}
FRESULT f_readdir(FF_DIR* dp, FILINFO* fno)
{
	const int i = dirSlot(dp, 0);
	if(i < 0) return FR_INVALID_OBJECT;
	memset(fno, 0, sizeof(*fno));
	while(dirs[i].pos < dirs[i].n)
	{
		struct dirent* e = dirs[i].list[dirs[i].pos++];
		if(dirs[i].pattern[0] && fnmatch(dirs[i].pattern, e->d_name, FNM_CASEFOLD) != 0)
			continue;
		snprintf(fno->fname, sizeof(fno->fname), "%s", e->d_name);
		char p[1400];
		struct stat st;
		snprintf(p, sizeof(p), "%s/%s", dirHost[i], e->d_name);
		if(stat(p, &st) == 0)
		{
			fno->fsize = (FSIZE_t)st.st_size;
			fno->fattrib = S_ISDIR(st.st_mode) ? AM_DIR : AM_ARC;
		}
		return FR_OK;
	}
	return FR_OK;	//fname[0] == 0: the end
}
FRESULT f_closedir(FF_DIR* dp)
{
	const int i = dirSlot(dp, 0);
	if(i < 0) return FR_OK;
	for(int k = 0; k < dirs[i].n; k++) free(dirs[i].list[k]);
	free(dirs[i].list);
	dirs[i].list = NULL;
	return FR_OK;
}
FRESULT f_findnext(FF_DIR* dp, FILINFO* fno) { return f_readdir(dp, fno); }
FRESULT f_findfirst(FF_DIR* dp, FILINFO* fno, const TCHAR* path, const TCHAR* pattern)
{
	FRESULT res = f_opendir(dp, path);
	if(res != FR_OK) return res;
	const int i = dirSlot(dp, 0);
	snprintf(dirs[i].pattern, sizeof(dirs[i].pattern), "%s", pattern);
	return f_readdir(dp, fno);
}
FRESULT f_stat(const TCHAR* path, FILINFO* fno)
{
	char p[1024];
	if(hostPath(path, p, sizeof(p))) return FR_NO_PATH;
	struct stat st;
	if(stat(p, &st)) return FR_NO_FILE;
	if(fno)
	{
		memset(fno, 0, sizeof(*fno));
		const char* base = strrchr(p, '/');
		snprintf(fno->fname, sizeof(fno->fname), "%s", base ? base + 1 : p);
		fno->fsize = (FSIZE_t)st.st_size;
		fno->fattrib = S_ISDIR(st.st_mode) ? AM_DIR : AM_ARC;
	}
	return FR_OK;
}
FRESULT f_chdir(const TCHAR* path)
{
	char p[1024];
	if(hostPath(path, p, sizeof(p))) return FR_NO_PATH;
	struct stat st;
	if(stat(p, &st) || !S_ISDIR(st.st_mode)) return FR_NO_PATH;
	//the card path: what follows the root
	const char* rel = p + strlen(root());
	snprintf(cwd, sizeof(cwd), "%s", *rel ? rel : "/");
	return FR_OK;
}
FRESULT f_mkdir(const TCHAR* path)
{
	char p[1024];
	if(hostPath(path, p, sizeof(p))) return FR_NO_PATH;
	return mkdir(p, 0777) == 0 ? FR_OK : (errno == EEXIST ? FR_EXIST : FR_DENIED);
}
FRESULT f_unlink(const TCHAR* path)
{
	char p[1024];
	if(hostPath(path, p, sizeof(p))) return FR_NO_PATH;
	struct stat st;
	if(stat(p, &st)) return FR_NO_FILE;
	return (S_ISDIR(st.st_mode) ? rmdir(p) : unlink(p)) == 0 ? FR_OK : FR_DENIED;
}
FRESULT f_rename(const TCHAR* oldPath, const TCHAR* newPath)
{
	char a[1024], b[1024];
	if(hostPath(oldPath, a, sizeof(a)) || hostPath(newPath, b, sizeof(b))) return FR_NO_PATH;
	return rename(a, b) == 0 ? FR_OK : FR_DENIED;
}
FRESULT f_mount(FATFS* fs, const TCHAR* path, BYTE opt) { (void)fs; (void)path; (void)opt; return FR_OK; }
FRESULT f_getcwd(TCHAR* buff, UINT len) { snprintf(buff, len, "%s", cwd); return FR_OK; }
