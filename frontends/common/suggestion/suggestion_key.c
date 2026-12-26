/*
 * SPDX-FileCopyrightText: 2026 hunmin contributors
 * SPDX-License-Identifier: LGPL-2.1-or-later
 *
 * suggestion_key.c - key storage (CSPRNG, atomic create/load, zeroize), private
 * directory permissions and the installation lock.
 */
#include "suggestion_key.h"

#include "suggestion_crypto.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <io.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#endif

static int make_path(char *out, size_t cap, const char *dir, const char *name) {
    int n = snprintf(out, cap, "%s/%s", dir, name);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
}

int hunmin_suggestion_default_dir(char *out, size_t cap) {
    if (!out || cap == 0) return -1;
#if defined(_WIN32)
    const char *base = getenv("LOCALAPPDATA");
    if (!base || !*base) return -1;
    int n = snprintf(out, cap, "%s\\hunmin", base);
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
#else
    const char *xdg = getenv("XDG_STATE_HOME");
    int n;
    if (xdg && *xdg)
        n = snprintf(out, cap, "%s/hunmin", xdg);
    else {
        const char *home = getenv("HOME");
        if (!home || !*home) return -1;
        n = snprintf(out, cap, "%s/.local/state/hunmin", home);
    }
    return (n > 0 && (size_t)n < cap) ? 0 : -1;
#endif
}

int suggestion_private_dir_ensure(const char *dir) {
    if (!dir || !*dir) return -1;
#if defined(_WIN32)
    if (!CreateDirectoryA(dir, NULL)) {
        DWORD e = GetLastError();
        if (e != ERROR_ALREADY_EXISTS) return -1;
    }
    DWORD attrs = GetFileAttributesA(dir);
    if (attrs == INVALID_FILE_ATTRIBUTES || !(attrs & FILE_ATTRIBUTE_DIRECTORY))
        return -1;
    return 0;
#else
    if (mkdir(dir, 0700) != 0 && errno != EEXIST) return -1;
    struct stat st;
    if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return -1;
    chmod(dir, 0700);
    return 0;
#endif
}

static int is_zero_key(const uint8_t key[32]) {
    uint8_t acc = 0;
    for (int i = 0; i < 32; i++) acc |= key[i];
    return acc == 0;
}

static int fill_random(uint8_t out[32]) {
#if defined(_WIN32)
    typedef BOOLEAN(WINAPI * rtl_gen_t)(PVOID, ULONG);
    HMODULE adv = LoadLibraryA("advapi32.dll");
    if (!adv) return -1;
    rtl_gen_t fn = (rtl_gen_t)(void *)GetProcAddress(adv, "SystemFunction036");
    BOOLEAN ok = fn ? fn(out, 32) : 0;
    FreeLibrary(adv);
    return ok ? 0 : -1;
#else
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0) return -1;
    size_t got = 0;
    while (got < 32) {
        ssize_t n = read(fd, out + got, 32 - got);
        if (n <= 0) { close(fd); return -1; }
        got += (size_t)n;
    }
    close(fd);
    return 0;
#endif
}

int suggestion_key_load(const char *dir, uint8_t key[32]) {
    if (!dir || !key) return -1;
    char path[2048];
    if (make_path(path, sizeof path, dir, HUNMIN_SUGGESTION_KEY_FILE) != 0) return -1;
    memset(key, 0, 32);
#if defined(_WIN32)
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(h, &info) ||
        (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
        info.nFileSizeLow != 32 || info.nFileSizeHigh != 0) {
        CloseHandle(h);
        return -1;
    }
    DWORD got = 0;
    BOOL ok = ReadFile(h, key, 32, &got, NULL);
    CloseHandle(h);
    if (!ok || got != 32 || is_zero_key(key)) {
        suggestion_secure_zero(key, 32);
        return -1;
    }
    return 0;
#else
    int flags = O_RDONLY;
#ifdef O_NOFOLLOW
    flags |= O_NOFOLLOW;
#endif
    int fd = open(path, flags);
    if (fd < 0) return -1;
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size != 32) {
        close(fd);
        return -1;
    }
    chmod(path, 0600);
    size_t got = 0;
    while (got < 32) {
        ssize_t n = read(fd, key + got, 32 - got);
        if (n <= 0) { close(fd); suggestion_secure_zero(key, 32); return -1; }
        got += (size_t)n;
    }
    close(fd);
    if (is_zero_key(key)) {
        suggestion_secure_zero(key, 32);
        return -1;
    }
    return 0;
#endif
}

#if !defined(_WIN32)
static int fsync_dir_posix(const char *dir) {
    int dfd = open(dir, O_RDONLY
#ifdef O_DIRECTORY
                   | O_DIRECTORY
#endif
    );
    if (dfd < 0) return -1;
    int rc = fsync(dfd);
    close(dfd);
    return rc == 0 ? 0 : -1;
}
#endif

int suggestion_key_ensure(const char *dir, uint8_t key[32], int *created) {
    if (created) *created = 0;
    if (!dir || !key) return -1;
    if (suggestion_key_load(dir, key) == 0) return 0;
    if (suggestion_private_dir_ensure(dir) != 0) return -1;
    /* Re-check under the caller's lock: a valid key always wins. */
    if (suggestion_key_load(dir, key) == 0) return 0;
    uint8_t fresh[32];
    for (int tries = 0; tries < 4; tries++) {
        if (fill_random(fresh) != 0) {
            suggestion_secure_zero(fresh, sizeof fresh);
            return -1;
        }
        if (!is_zero_key(fresh)) break;
    }
    if (is_zero_key(fresh)) {
        suggestion_secure_zero(fresh, sizeof fresh);
        return -1;
    }
    char target[2048], temp[2048];
    if (make_path(target, sizeof target, dir, HUNMIN_SUGGESTION_KEY_FILE) != 0 ||
        make_path(temp, sizeof temp, dir, "suggestion-key.tmp") != 0) {
        suggestion_secure_zero(fresh, sizeof fresh);
        return -1;
    }
#if defined(_WIN32)
    char tmpname[2048];
    snprintf(tmpname, sizeof tmpname, "%s.tmp.%lu.%lu", target,
             (unsigned long)GetCurrentProcessId(), (unsigned long)GetTickCount());
    HANDLE h = CreateFileA(tmpname, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        suggestion_secure_zero(fresh, sizeof fresh);
        return -1;
    }
    DWORD wrote = 0;
    BOOL ok = WriteFile(h, fresh, 32, &wrote, NULL) && wrote == 32 &&
              FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok ||
        !MoveFileExA(tmpname, target,
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileA(tmpname);
        suggestion_secure_zero(fresh, sizeof fresh);
        return -1;
    }
#else
    char tmpname[2048];
    int tfd = -1;
    for (int attempt = 0; attempt < 32 && tfd < 0; attempt++) {
        snprintf(tmpname, sizeof tmpname, "%s.tmp.%lu.%d", target,
                 (unsigned long)getpid(), attempt);
        tfd = open(tmpname, O_WRONLY | O_CREAT | O_EXCL, 0600);
    }
    if (tfd < 0) {
        suggestion_secure_zero(fresh, sizeof fresh);
        return -1;
    }
    size_t wrote = 0;
    int ok = 1;
    while (wrote < 32) {
        ssize_t n = write(tfd, fresh + wrote, 32 - wrote);
        if (n <= 0) { ok = 0; break; }
        wrote += (size_t)n;
    }
    if (ok && fsync(tfd) != 0) ok = 0;
    close(tfd);
    chmod(tmpname, 0600);
    if (ok && rename(tmpname, target) != 0) ok = 0;
    if (!ok) {
        unlink(tmpname);
        suggestion_secure_zero(fresh, sizeof fresh);
        return -1;
    }
    fsync_dir_posix(dir);
#endif
    memcpy(key, fresh, 32);
    suggestion_secure_zero(fresh, sizeof fresh);
    if (created) *created = 1;
    return 0;
}

#if defined(_WIN32)
static int lock_acquire_windows(const char *dir, int exclusive, int timeout_ms,
                                hunmin_suggestion_lock *out) {
    char path[2048];
    if (make_path(path, sizeof path, dir, HUNMIN_SUGGESTION_LOCK_FILE) != 0) return -1;
    HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, NULL,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return -1;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    DWORD flags = exclusive ? LOCKFILE_EXCLUSIVE_LOCK : 0;
    DWORD start = GetTickCount();
    for (;;) {
        if (LockFileEx(h, flags | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &ov)) {
            out->handle = (intptr_t)h;
            out->valid = 1;
            return 0;
        }
        if ((int)(GetTickCount() - start) >= timeout_ms) break;
        Sleep(2);
    }
    CloseHandle(h);
    return -1;
}
#else
static int lock_acquire_posix(const char *dir, int exclusive, int timeout_ms,
                              hunmin_suggestion_lock *out) {
    char path[2048];
    if (make_path(path, sizeof path, dir, HUNMIN_SUGGESTION_LOCK_FILE) != 0) return -1;
    int fd = open(path, O_RDWR | O_CREAT, 0600);
    if (fd < 0) return -1;
    struct flock fl;
    memset(&fl, 0, sizeof fl);
    fl.l_type = exclusive ? F_WRLCK : F_RDLCK;
    fl.l_whence = SEEK_SET;
    fl.l_start = 0;
    fl.l_len = 0;
    long start_ms = 0;
    for (;;) {
        if (fcntl(fd, F_SETLK, &fl) == 0) {
            out->handle = fd;
            out->valid = 1;
            return 0;
        }
        if (timeout_ms <= 0 || start_ms >= timeout_ms) break;
        usleep(2000);
        start_ms += 2;
    }
    close(fd);
    return -1;
}
#endif

int suggestion_lock_acquire(const char *dir, int exclusive, int timeout_ms,
                       hunmin_suggestion_lock *out) {
    if (out) { out->handle = -1; out->valid = 0; }
    if (!dir || !out) return -1;
#if defined(_WIN32)
    return lock_acquire_windows(dir, exclusive, timeout_ms, out);
#else
    return lock_acquire_posix(dir, exclusive, timeout_ms, out);
#endif
}

void suggestion_lock_release(hunmin_suggestion_lock *lock) {
    if (!lock || !lock->valid) return;
#if defined(_WIN32)
    HANDLE h = (HANDLE)lock->handle;
    OVERLAPPED ov;
    memset(&ov, 0, sizeof ov);
    UnlockFileEx(h, 0, 1, 0, &ov);
    CloseHandle(h);
#else
    int fd = (int)lock->handle;
    struct flock fl;
    memset(&fl, 0, sizeof fl);
    fl.l_type = F_UNLCK;
    fl.l_whence = SEEK_SET;
    fcntl(fd, F_SETLK, &fl);
    close(fd);
#endif
    lock->valid = 0;
    lock->handle = -1;
}

static int path_exists(const char *dir) {
#if defined(_WIN32)
    DWORD a = GetFileAttributesA(dir);
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(dir, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

static void unlink_path(const char *dir, const char *name) {
    char path[2048];
    if (make_path(path, sizeof path, dir, name) != 0) return;
#if defined(_WIN32)
    DeleteFileA(path);
#else
    unlink(path);
#endif
}

static void remove_key_temp_files(const char *dir) {
#if defined(_WIN32)
    char pat[2048];
    snprintf(pat, sizeof pat, "%s\\suggestion-key.tmp*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            char p[2048];
            if (make_path(p, sizeof p, dir, fd.cFileName) == 0) DeleteFileA(p);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *ent;
    while ((ent = readdir(dp)) != NULL) {
        if (strncmp(ent->d_name, "suggestion-key.tmp", 13) == 0 ||
            strcmp(ent->d_name, "suggestion-key.deleted") == 0) {
            char p[2048];
            if (make_path(p, sizeof p, dir, ent->d_name) == 0) unlink(p);
        }
    }
    closedir(dp);
#endif
}

int suggestion_reset_locked(const char *dir) {
    if (!dir) return -1;
    if (!path_exists(dir)) return 0;
    /* Delete/rotate the key FIRST, durably, then the data files. */
    char key[2048];
    if (make_path(key, sizeof key, dir, HUNMIN_SUGGESTION_KEY_FILE) == 0) {
#if defined(_WIN32)
        char deleted_name[2048];
        snprintf(deleted_name, sizeof deleted_name, "%s.deleted", key);
        if (MoveFileExA(key, deleted_name, MOVEFILE_WRITE_THROUGH))
            DeleteFileA(deleted_name);
        else
            DeleteFileA(key);
#else
        char deleted[2048];
        snprintf(deleted, sizeof deleted, "%s.deleted", key);
        if (rename(key, deleted) == 0) {
            fsync_dir_posix(dir);
            unlink(deleted);
        } else {
            unlink(key);
        }
        fsync_dir_posix(dir);
#endif
    }
    remove_key_temp_files(dir);
    unlink_path(dir, HUNMIN_SUGGESTION_RING_FILE);
    unlink_path(dir, HUNMIN_SUGGESTION_RING_FILE ".tmp");
    unlink_path(dir, HUNMIN_SUGGESTION_STATE_A);
    unlink_path(dir, HUNMIN_SUGGESTION_STATE_B);
#if !defined(_WIN32)
    fsync_dir_posix(dir);
#endif
    return 0;
}

int suggestion_reset_directory(const char *dir) {
    if (!dir || !path_exists(dir)) return 0;
    hunmin_suggestion_lock lock;
    if (suggestion_lock_acquire(dir, 1, 500, &lock) != 0) return -1;
    int rc = suggestion_reset_locked(dir);
    suggestion_lock_release(&lock);
    return rc;
}
