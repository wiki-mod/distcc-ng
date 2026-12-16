/* -*- c-file-style: "java"; indent-tabs-mode: nil; tab-width: 4; fill-column: 78 -*-
 *
 * distcc -- A simple distributed compiler system
 *
 * Copyright (C) 2002, 2003 by Martin Pool <mbp@samba.org>
 * Copyright 2007 Google Inc.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301,
 * USA.
 */

#include <config.h>

#include <assert.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <netdb.h>
#include <ctype.h>

#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <sys/socket.h>

#include <netinet/in.h>

#ifdef HAVE_SYS_RESOURCE_H
#include <sys/resource.h>
#endif

#ifdef HAVE_SYS_LOADAVG_H
#include <sys/loadavg.h>
#endif

#include <sys/param.h>

#include "distcc.h"
#include "trace.h"
#include "util.h"
#include "exitcode.h"
#include "snprintf.h"



/*
 * What: Logs resource usage before exiting.
 * Why: Sampling failures must not block process exit.
 * From: #371, #373
 */
void dcc_exit(int exitcode)
{
    struct rusage self_ru, children_ru;

    if (getrusage(RUSAGE_SELF, &self_ru)) {
        rs_log_warning("getrusage(RUSAGE_SELF) failed: %s", strerror(errno));
        memset(&self_ru, 0, sizeof self_ru);
    }
    if (getrusage(RUSAGE_CHILDREN, &children_ru)) {
        rs_log_warning("getrusage(RUSAGE_CHILDREN) failed: %s", strerror(errno));
        memset(&children_ru, 0, sizeof children_ru);
    }

    rs_log(RS_LOG_INFO,
           "exit: code %d; self: %d.%06d user %d.%06d sys; children: %d.%06d user %d.%06d sys",
           exitcode,
           (int) self_ru.ru_utime.tv_sec, (int) self_ru.ru_utime.tv_usec,
           (int) self_ru.ru_stime.tv_sec, (int) self_ru.ru_stime.tv_usec,
           (int) children_ru.ru_utime.tv_sec, (int) children_ru.ru_utime.tv_usec,
           (int) children_ru.ru_stime.tv_sec, (int)  children_ru.ru_stime.tv_usec);

    exit(exitcode);
}


/*
 * What: Tests for a suffix on a validated string.
 * Why: Null arguments indicate a caller invariant bug.
 * From: #371, #373
 */
int str_endswith(const char *tail, const char *tiger)
{
    size_t len_tail, len_tiger;

    assert(tail != NULL);
    assert(tiger != NULL);

    len_tail = strlen(tail);
    len_tiger = strlen(tiger);

    if (len_tail > len_tiger)
        return 0;

    return !strcmp(tiger + len_tiger - len_tail, tail);
}


/*
 * What: Tests for a prefix on a validated string.
 * Why: Null arguments indicate a caller invariant bug.
 * From: #371, #373
 */
int str_startswith(const char *head, const char *worm)
{
    assert(head != NULL);
    assert(worm != NULL);

    return !strncmp(head, worm, strlen(head));
}



/*
 * What: Finds a complete string in the argument vector.
 * Why: An unbuilt vector is a caller invariant bug.
 * From: #371, #373
 */
int argv_contains(char **argv, const char *s)
{
    assert(argv != NULL);
    assert(s != NULL);

    while (*argv) {
        if (!strcmp(*argv, s))
            return 1;
        argv++;
    }
    return 0;
}


/*
 * What: Redirects a descriptor to a named file.
 * Why: Children inherit fixed descriptor numbers.
 */
int dcc_redirect_fd(int fd, const char *fname, int mode)
{
    int newfd;

    /*
     * What: Closes the descriptor before reopening it.
     * Why: The requested slot can already be unused.
     */
    close(fd);

    newfd = open(fname, mode, 0666);
    if (newfd == -1) {
        rs_log_crit("failed to reopen fd%d onto %s: %s",
                    fd, fname, strerror(errno));
        return EXIT_IO_ERROR;
    } else if (newfd != fd) {
        rs_log_crit("oops, reopened fd%d onto fd%d?", fd, newfd);
        return EXIT_IO_ERROR;
    }

    return 0;
}



/*
 * What: Returns the cached host name or UNKNOWN.
 * Why: Repeated diagnostics need no fresh lookup.
 */
char *dcc_gethostname(void)
{
    static char myname[100] = "\0";

    if (!myname[0]) {
        if (gethostname(myname, sizeof myname - 1) == -1)
            strcpy(myname, "UNKNOWN");
    }

    return myname;
}


/*
 * What: Reads 0 or 1 from an environment setting.
 * Why: Missing or invalid text keeps the caller default.
 */
int dcc_getenv_bool(const char *name, int default_value)
{
    const char *e;

    e = getenv(name);
    if (!e || !*e)
        return default_value;
    if (!strcmp(e, "1"))
        return 1;
    else if (!strcmp(e, "0"))
        return 0;
    else
        return default_value;
}


#define IS_LEGAL_DOMAIN_CHAR(c) (isalnum((uint8_t)c) || ((c) == '-') || ((c) == '.'))

/*
 * What: Returns the domain suffix of the host name.
 * Why: Qualified environment names can avoid DNS.
 */
int dcc_get_dns_domain(const char **domain_name)
{
/*
 * What: Keeps the unconditional FQDN lookup disabled.
 * Why: DNS retries can delay the hostname lookup.
 */
#if 0

    static char host_name[1024];
    struct hostent *h;
    int ret;

    ret = gethostname(host_name, sizeof(host_name));
    if (ret != 0)
        return -1;

    h = gethostbyname(host_name);
    if (h == NULL) {
        rs_log_error("failed to look up self \"%s\": %s", host_name,
                     hstrerror(h_errno));
        return -1;
    }

    strncpy(host_name, h->h_name, sizeof(host_name) - 1);
    host_name[sizeof(host_name) - 1] = '\0';
    *domain_name = strchr(h->h_name, '.');

#else
    const char *envh, *envh2;
    int i;
    const int MAXDOMAINLEN = 512;

    /*
     * What: Accepts a qualified name from HOST.
     * Why: Many shells supply an unqualified HOST value.
     */
    envh = getenv("HOST");
    if (envh && !strchr(envh, '.'))
        envh = NULL;

    /*
     * What: Checks HOSTNAME as another qualified name source.
     * Why: The shell may not export its hostname setting.
     */
    envh2 = getenv("HOSTNAME");
    if (envh2 && !strchr(envh2, '.'))
        envh2 = NULL;

    /*
     * What: Prefers the longer qualified name.
     * Why: One environment value can omit domain labels.
     */
    if (envh2 && (!envh || (strlen(envh) < strlen(envh2))))
        envh = envh2;

    /*
     * What: Falls back to the system host name and resolver.
     * Why: Neither environment variable is guaranteed usable.
     */
    if (!envh || !strchr(envh, '.')) {
        static char host_name[1024];
        struct hostent *h;
        int ret;

        ret = gethostname(host_name, sizeof(host_name));
        if (ret != 0)
            return -1;

        /*
         * What: Resolves the host name when it is unqualified.
         * Why: A dotted hostname already carries a domain suffix.
         */
        if (!strchr(host_name, '.')) {
            h = gethostbyname(host_name);
            if (h == NULL) {
                rs_log_error("failed to look up self \"%s\": %s", host_name,
                             hstrerror(h_errno));
                return -1;
            }
            strncpy(host_name, h->h_name, sizeof(host_name) - 1);
            host_name[sizeof(host_name) - 1] = '\0';
        }
        envh = host_name;
    }

    /*
     * What: Validates the length and characters of the name.
     * Why: Environment values are not trusted as DNS names.
     */
    for (i=0; envh[i] != '\0'; i++) {
        if (i > MAXDOMAINLEN || !IS_LEGAL_DOMAIN_CHAR(envh[i])) {
            rs_log_error("HOST/HOSTNAME present in environment but illegal: '%s'", envh);
            return -1;
        }
    }
    *domain_name = strchr(envh, '.');
#endif

    if (*domain_name == NULL)
        return -1;

    (*domain_name)++;
    return ((*domain_name)[0] == '\0') ? -1 : 0;
}



/*
 * What: Changes the close-on-exec flag on a descriptor.
 * Why: Other descriptor flags must survive the update.
 */
int set_cloexec_flag (int desc, int value)
{
    int oldflags = fcntl (desc, F_GETFD, 0);
    if (oldflags < 0)
        return oldflags;
    if (value != 0)
        oldflags |= FD_CLOEXEC;
    else
        oldflags &= ~FD_CLOEXEC;
    return fcntl (desc, F_SETFD, oldflags);
}


/*
 * What: Switches between ignored and default SIGPIPE.
 * Why: Distcc uses EPIPE; children may need the signal.
 */
int dcc_ignore_sigpipe(int val)
{
    if (signal(SIGPIPE, val ? SIG_IGN : SIG_DFL) == SIG_ERR) {
        rs_log_warning("signal(SIGPIPE, %s) failed: %s",
                       val ? "ignore" : "default",
                       strerror(errno));
        return EXIT_DISTCC_FAILED;
    }
    return 0;
}

/*
 * What: Trims PATH after the last compiler masquerade.
 * Why: Recursive compiler discovery must be avoided.
 */
int dcc_trim_path(const char *compiler_name)
{
    const char *envpath, *newpath, *p, *n;
    char linkbuf[MAXPATHLEN], *buf;
    struct stat sb;
    size_t len;

    if (!(envpath = getenv("PATH"))) {
        rs_trace("PATH seems not to be defined");
        return 0;
    }

    rs_trace("original PATH %s", envpath);
    rs_trace("looking for \"%s\"", compiler_name);

    /*
     * What: Allocates space for a PATH component and command.
     * Why: One PATH entry can occupy the whole PATH string.
     */
    if (!(buf = malloc(strlen(envpath)+1+strlen(compiler_name)+1))) {
        rs_log_error("failed to allocate buffer for PATH munging");
        return EXIT_OUT_OF_MEMORY;
    }

    for (n = p = envpath, newpath = NULL; *n; p = n) {
        n = strchr(p, ':');
        if (n)
            len = n++ - p;
        else {
            len = strlen(p);
            n = p + len;
        }
        strncpy(buf, p, len);

        sprintf(buf + len, "/%s", compiler_name);
        if (lstat(buf, &sb) == -1)
            continue;
        if (!S_ISLNK(sb.st_mode))
            break;
        if ((len = readlink(buf, linkbuf, sizeof linkbuf)) <= 0)
            continue;
        linkbuf[len] = '\0';
        if (strstr(linkbuf, "distcc")) {
            newpath = n;
        }
    }

    if (newpath) {
        int ret = dcc_set_path(newpath);
        if (ret)
            return ret;
    } else
        rs_trace("not modifying PATH");

    free(buf);
    return 0;
}

/*
 * What: Installs a new PATH value in the environment.
 * Why: The environment retains the allocated buffer.
 */
int dcc_set_path(const char *newpath)
{
    char *buf;

    if (asprintf(&buf, "PATH=%s", newpath) <= 0 || !buf) {
        rs_log_error("failed to allocate buffer for new PATH");
        return EXIT_OUT_OF_MEMORY;
    }
    rs_trace("setting %s", buf);
    if (putenv(buf) < 0) {
        rs_log_error("putenv PATH failed");
        return EXIT_FAILURE;
    }
    return 0;
}

/*
 * What: Returns a lexically normalized absolute path.
 * Why: Remote path mapping must not follow symlinks.
 */
char *dcc_abspath(const char *path, int path_len)
{
    static char buf[MAXPATHLEN];
    unsigned len;
    char *p, *slash;

    if (*path == '/')
        len = 0;
    else {
        char *ret;
#ifdef HAVE_GETCWD
        ret = getcwd(buf, sizeof buf);
        if (ret == NULL) {
          rs_log_crit("getcwd failed: %s", strerror(errno));
        }
#else
        ret = getwd(buf);
        if (ret == NULL) {
          rs_log_crit("getwd failed: %s", strerror(errno));
        }
#endif
        len = strlen(buf);
        if (len >= sizeof buf) {
            rs_log_crit("getwd overflowed in dcc_abspath()");
        }
        buf[len++] = '/';
    }
    if (path_len <= 0)
        path_len = strlen(path);
    if (path_len >= 2 && *path == '.' && path[1] == '/') {
        path += 2;
        path_len -= 2;
    }
    if (len + (unsigned)path_len >= sizeof buf) {
        rs_log_error("path overflowed in dcc_abspath()");
        exit(EXIT_OUT_OF_MEMORY);
    }
    strncpy(buf + len, path, path_len);
    buf[len + path_len] = '\0';
    for (p = buf+len-(len > 0); (p = strstr(p, "/../")) != NULL; p = slash) {
        *p = '\0';
        if (!(slash = strrchr(buf, '/')))
            slash = p;
        strcpy(slash, p+3);
    }
    return buf;
}

/*
 * What: Compares two timevals for ordering.
 * Why: Second equality requires a microsecond comparison.
 */
int dcc_timecmp(struct timeval a, struct timeval b) {
    if (a.tv_sec < b.tv_sec) {
        return -1;
    } else if (a.tv_sec > b.tv_sec) {
        return 1;
    } else if (a.tv_usec < b.tv_usec) {
        return -1;
    } else if (a.tv_usec > b.tv_usec) {
        return 1;
    } else {
        return 0;
    }
}


/*
 * What: Reads the runnable task count on Linux.
 * Why: Other systems cannot supply this procfs count.
 */
int dcc_getcurrentload(void) {
#if defined(linux)
  double stats[3];
  int running;
  int total;
  int last_pid;
  int retval;

  FILE *f = fopen("/proc/loadavg", "r");
  if (NULL == f)
      return -1;

  retval = fscanf(f, "%lf %lf %lf %d/%d %d", &stats[0], &stats[1], &stats[2],
                  &running, &total, &last_pid);
  fclose(f);

  if (6 != retval)
      return -1;

  return running;
#else
  return -1;
#endif
}

/*
 * What: Fills the one-, five- and fifteen-minute loads.
 * Why: Missing samples must be distinguishable from zero.
 */
void dcc_getloadavg(double loadavg[3]) {
  int num;
  int i;

#if defined(HAVE_GETLOADAVG)
  num = getloadavg(loadavg, 3);
#else
  num = 0;
#endif

  if (num < 0)
      num = 0;

  for (i=num; i < 3; ++i)
      loadavg[i] = -1;
}


/*
 * What: Copies one prefix and advances its input cursor.
 * Why: The caller must retain the separator for parsing.
 */
int dcc_dup_part(const char **psrc, char **pdst, const char *sep)
{
    size_t len;

    len = strcspn(*psrc, sep);
    if (len == 0) {
        *pdst = NULL;
    } else {
        if (!(*pdst = malloc(len + 1))) {
            rs_log_error("failed to allocate string duplicate: %d", (int) len);
            return EXIT_OUT_OF_MEMORY;
        }
        strncpy(*pdst, *psrc, len);
        (*pdst)[len] = '\0';
        (*psrc) += len;
    }

    return 0;
}



/*
 * What: Unlinks a path and accepts a missing file.
 * Why: Repeated cleanup must not fail after removal.
 */
int dcc_remove_if_exists(const char *fname)
{
    if (unlink(fname) && errno != ENOENT) {
        rs_log_warning("failed to unlink %s: %s", fname,
                       strerror(errno));
        return EXIT_IO_ERROR;
    }
    return 0;
}

/*
 * What: Finds an executable command along PATH.
 * Why: Skipping masquerade directories prevents recursion.
 */
int dcc_which(const char *command, char **out)
{
    char *loc = NULL, *_loc = NULL, *path, *next_colon;
    size_t dir_len;
    char *next_path = getenv("PATH");
    while (1) {
        path = next_path;
        if (!path) {
            free(loc);
            return -ENOENT;
        }
        next_colon = strchr(path, ':');
        if (!next_colon) {
            next_path = NULL;
            dir_len = strlen(path);
        } else {
            next_path = next_colon + 1;
            dir_len = next_colon - path;
        }
        _loc = realloc(loc, dir_len + strlen(command) + 2);
        if (!_loc) {
            free(loc);
            return -ENOMEM;
        }
        loc = _loc;
        strncpy(loc, path, dir_len);
        loc[dir_len] = '\0';
        if (strstr(loc, "distcc"))
            continue;
        strcat(loc, "/");
        strcat(loc, command);
        if (access(loc, X_OK) == 0) {
            *out = loc;
            return 0;
        }
    }
}

#ifdef linux
/*
 * What: Reads available memory in MiB and closes the file.
 * Why: Callers distinguish unavailable memory with -1.
 */
static int dcc_get_proc_meminfo_mem_available(FILE* f) {
    int mem_available = -1;
    char line[512];

    char key[128];
    /*
     * What: Initializes the parsed memory value and unit.
     * Why: Scan guards must precede all later buffer reads.
     * From: #143
     */
    long value = 0;
    char unit[5] = "";
    char magnitude;

    if (f == NULL)
        return -1;

    while (fgets(line, sizeof(line), f) != NULL) {
        if (sscanf(line, "%127s %ld %4s", key, &value, unit) != 3)
            continue;
        if (strncmp(key, "MemAvailable:", sizeof("MemAvailable:")) == 0)
            break;
    }

    if (feof(f) || ferror(f)) {
        fclose(f);
        return -1;
    }
    fclose(f);

    mem_available = value;
    magnitude = unit[0];

    switch (magnitude) {
        case 'T':
            mem_available *= 1024;
            FALLTHROUGH;
        case 'G':
            mem_available *= 1024;
            FALLTHROUGH;
        case 'M':
            break;
        case 'K':
        case 'k':
            mem_available /= 1024;
            break;
        default:
            rs_log_warning("/proc/meminfo: 'MemAvailable' is \"%d %.4s\", "
                           "unhandled unit '%c'!",
                           mem_available, unit, magnitude);
            mem_available = -1;
            break;
    }

    return mem_available;
}
#endif

/*
 * What: Reads Linux task states and memory statistics.
 * Why: Unsupported systems return explicit sentinels.
 */
void dcc_get_proc_stats(int *num_D,
                        int *mem_available,
                        int *max_RSS,
                        char **max_RSS_name) {
#ifdef linux
    DIR *proc = opendir("/proc");
    struct dirent *procsubdir;
    static int pagesize = -1;
    static char RSS_name[1024];
    char statfile[1024];
    FILE *f;
    char name[1024];
    char state;
    int pid;
    int rss_size;
    int l;
    char *c;
    int isCC;

    /*
     * What: Initializes the page-size conversion factor.
     * Why: Procfs reports resident memory as a page count.
     */
    if (pagesize == -1) {
#if HAVE_GETPAGESIZE
        pagesize = getpagesize();
#else
        pagesize = 8192;
#endif
    }

    *num_D = 0;
    *max_RSS = 0;
    *max_RSS_name = RSS_name;
    RSS_name[0] = 0;

    f = fopen("/proc/meminfo", "r");
    if (f != NULL)
        *mem_available = dcc_get_proc_meminfo_mem_available(f);
    else
        *mem_available = -1;

    while ((procsubdir = readdir(proc)) != NULL) {
        if (sscanf(procsubdir->d_name, "%d", &pid) != 1)
            continue;

        strcpy(statfile, "/proc/");
        strcat(statfile, procsubdir->d_name);
        strcat(statfile, "/stat");

        f = fopen(statfile, "r");
        if (f == NULL)
            continue;

        if (fscanf(f, "%*d %1023s %c %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %*d %d",
                        name, &state, &rss_size) != 3) {
            fclose(f);
            continue;
        }

        /*
         * What: Converts each RSS sample from pages to KiB.
         * Why: The published memory counter is not in pages.
         */
        rss_size = (rss_size * pagesize) / 1024;

        if (state == 'D') {
            (*num_D)++;
        }

        l = strlen(RSS_name);
        c = RSS_name;

        /*
         * What: Checks for compiler-like suffixes in the RSS name.
         * Why: Compiler processes can skew the RSS statistic.
         */
        isCC = (l >= 2) && ((c[l-1] == 'c' && c[l-2] == 'c')
                                || (c[l-1] == '+' && c[l-2] == '+'));
        if ((rss_size > *max_RSS) && !isCC) {
            *max_RSS = rss_size;
            strncpy(RSS_name, name, 1024);
        }

        fclose(f);
    }

    closedir(proc);
#else
    static char RSS_name[] = "none";
    *num_D = -1;
    *mem_available = -1;
    *max_RSS = -1;
    *max_RSS_name = RSS_name;
#endif
}


/*
 * What: Reads Linux disk sector counters since boot.
 * Why: Individual partition counters would double count.
 */
void dcc_get_disk_io_stats(int *n_reads, int *n_writes) {
#if defined(linux)
    int retval;
    int kernel26 = 1;
    FILE *f;
    int reads, writes;
    /*
     * What: Initializes the parsed device number and name.
     * Why: Scan guards must precede all later buffer reads.
     * From: #143
     */
    int minor = 0;
    char dev[100] = "";
    char tmp[1024];

    *n_reads = 0;
    *n_writes = 0;

    f = fopen("/proc/diskstats", "r");
    if (f == NULL) {
        if (errno != ENOENT)
            return;

        /*
         * What: Falls back to the legacy partitions statistics.
         * Why: Older kernels can lack the diskstats file.
         */
        f = fopen("/proc/partitions", "r");
        if (f == NULL)
            return;
        kernel26 = 0;
    }

    /*
     * What: Advances past the legacy procfs column headings.
     * Why: The old partitions format starts with headers.
     */
    if (!kernel26) {
        retval = fscanf(f,
            "%*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s %*s");
        if (retval == EOF) {
            fclose(f);
            return;
        }
    }

    while (1) {
        if (kernel26)
            retval = fscanf(f, " %*d %d %s", &minor, dev);
        else
            retval = fscanf(f, " %*d %d %*d %s", &minor, dev);

        if (retval == EOF || retval != 2)
            break;

        if (minor % 64 == 0
                && ((dev[0] == 'h' && dev[1] == 'd' && dev[2] == 'a')
                    || (dev[0] == 's' && dev[1] == 'd' && dev[2] == 'a'))) {
            retval = fscanf(f, " %*d %*d %d %*d %*d %*d %d %*d %*d %*d %*d",
                            &reads, &writes);
            if (retval == EOF || retval != 2)
                break;

            /*
             * What: Adds sectors only for whole-disk entries.
             * Why: Their totals already include the partitions.
             */
            *n_reads += reads;
            *n_writes += writes;
        } else {
#if 0
            /*
             * What: Keeps the per-partition scan disabled.
             * Why: Per-partition totals would count I/O twice.
             */
            retval = fscanf(f, " %*d %d %*d %d", &reads, &writes);
            if (retval == EOF || retval != 2)
                break;
#endif
            /*
             * What: Discards the rest of the device row.
             * Why: Unselected rows must not feed the next scan.
             */
            if (fgets(tmp, 1024, f) == NULL)
              break;
        }
    }

    fclose(f);
#else
    *n_reads = 0;
    *n_writes = 0;
#endif
}


#ifndef HAVE_STRLCPY
/*
 * What: Copies a string with bounded NUL termination.
 * Why: Platforms without strlcpy need the same contract.
 */
 size_t strlcpy(char *d, const char *s, size_t bufsize)
{
    size_t len = strlen(s);
    size_t ret = len;
    if (bufsize <= 0) return 0;
    if (len >= bufsize) len = bufsize-1;
    memcpy(d, s, len);
    d[len] = 0;
    return ret;
}
#endif

#ifndef HAVE_STRSEP
/*
 * What: Splits one token at a delimiter in place.
 * Why: Platforms without strsep need compatible parsing.
 */
static char* strsep(char** str, const char* delims)
{
    char* token;

    if (*str == NULL) {
        return NULL;
    }

    token = *str;
    while (**str != '\0') {
        if (strchr(delims, **str) != NULL) {
            **str = '\0';
            (*str)++;
            return token;
        }
        (*str)++;
    }
    *str = NULL;
    return token;
}
#endif

/*
 * What: Builds a terminated argv from whitespace tokens.
 * Why: Each token must outlive the mutable input copy.
 */
int dcc_tokenize_string(const char *input, char ***argv_ptr)
{
    size_t n_spaces = 0;
    char *for_count;
    char **ap;
    char *input_copy;

    /*
     * What: Copies the input before tokenization.
     * Why: The in-place splitter mutates its argument.
     */
    input_copy = strdup(input);
    if (input_copy == NULL)
        return 1;

    for (for_count = input_copy; *for_count; for_count++)
        if (isspace((uint8_t)*for_count))
            n_spaces++;

    /*
     * What: Reserves pointers for all tokens and the sentinel.
     * Why: Each separator can bound one additional token.
     */
    *argv_ptr = malloc(sizeof(char*) * (n_spaces + 1 + 1));
    if (*argv_ptr == NULL) {
        free(input_copy);
        return 1;
    }

    ap = *argv_ptr;
    while((*ap = strsep(&input_copy, " \t\n")) != NULL) {

      if (**ap == '\0')
          continue;

      *ap = strdup(*ap);
      if (*ap == NULL) {
          char **p;
          for (p = *argv_ptr; *p; p++) {
            free(*p);
          }
          free(*argv_ptr);
          free(input_copy);
          return 1;
      }

      ap++;
    }
    free(input_copy);
    return 0;
}

#ifndef HAVE_GETLINE
/*
 * What: Reads one line into a growable caller buffer.
 * Why: Systems without getline need the same EOF result.
 */
ssize_t getline(char **lineptr, size_t *n, FILE *stream) {
    static const int buffer_size_increment = 100;
    char *buffer;
    size_t size;
    size_t bytes_read;
    int c;
    char *new_buffer;

    if (lineptr == NULL || stream == NULL || n == NULL ||
            (*lineptr == NULL && *n != 0)) {
        return -1;
    }

    buffer = *lineptr;
    size = *n;

    bytes_read = 0;
    do {
        /*
         * What: Checks capacity before storing the next byte.
         * Why: The buffer also needs a terminating NUL.
         */
        if (bytes_read + 1 > size) {
            size += buffer_size_increment;
            new_buffer = realloc(buffer, size);
            if (new_buffer == NULL) {
                /*
                 * What: Preserves the allocation and reports ENOMEM.
                 * Why: No FILE operation marks allocation failure.
                 */
                *lineptr = buffer;
                *n = size - buffer_size_increment;
                errno = ENOMEM;
                return -1;
            }
            buffer = new_buffer;
        }
        if ((c = fgetc(stream)) == EOF)
            break;
        buffer[bytes_read++] = c;
    } while (c != '\n');
    buffer[bytes_read] = '\0';

    *lineptr = buffer;
    *n = size;

    return bytes_read == 0 ? -1 : (ssize_t) bytes_read;
}
#endif

/* from old systemd

   Copyright 2010 Lennart Poettering

   Permission is hereby granted, free of charge, to any person
   obtaining a copy of this software and associated documentation files
   (the "Software"), to deal in the Software without restriction,
   including without limitation the rights to use, copy, modify, merge,
   publish, distribute, sublicense, and/or sell copies of the Software,
   and to permit persons to whom the Software is furnished to do so,
   subject to the following conditions:

   The above copyright notice and this permission notice shall be
   included in all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
   EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
   MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
   NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS
   BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN
   ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
   CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
   SOFTWARE.
 */
/*
 * What: Checks socket type and listening state.
 * Why: Callers need a reusable descriptor probe.
 */
static int sd_is_socket_internal(int fd, int type, int listening) {
        struct stat st_fd;

        if (fd < 0 || type < 0)
                return -EINVAL;

        if (fstat(fd, &st_fd) < 0)
                return -errno;

        if (!S_ISSOCK(st_fd.st_mode))
                return 0;

        if (type != 0) {
                int other_type = 0;
                socklen_t l = sizeof(other_type);

                if (getsockopt(fd, SOL_SOCKET, SO_TYPE, &other_type, &l) < 0)
                        return -errno;

                if (l != sizeof(other_type))
                        return -EINVAL;

                if (other_type != type)
                        return 0;
        }

        if (listening >= 0) {
                int accepting = 0;
                socklen_t l = sizeof(accepting);

                if (getsockopt(fd, SOL_SOCKET, SO_ACCEPTCONN, &accepting, &l) < 0)
                        return -errno;

                if (l != sizeof(accepting))
                        return -EINVAL;

                if (!accepting != !listening)
                        return 0;
        }

        return 1;
}

union sockaddr_union {
        struct sockaddr sa;
        struct sockaddr_in in4;
        struct sockaddr_in6 in6;
        struct sockaddr_un un;
        struct sockaddr_storage storage;
};

/*
 * What: Checks a socket type, family and listen state.
 * Why: Family zero intentionally accepts any address.
 */
int not_sd_is_socket(int fd, int family, int type, int listening) {
        int r;

        if (family < 0)
                return -EINVAL;

        r = sd_is_socket_internal(fd, type, listening);
        if (r <= 0)
                return r;

        if (family > 0) {
                union sockaddr_union sockaddr = {};
                socklen_t l = sizeof(sockaddr);

                if (getsockname(fd, &sockaddr.sa, &l) < 0)
                        return -errno;

                if ((size_t)l < sizeof(sa_family_t))
                        return -EINVAL;

                return sockaddr.sa.sa_family == family;
        }

        return 1;
}
