/* -*- c-file-style: "java"; indent-tabs-mode: nil; tab-width: 4; fill-column: 78 -*-
 *
 * distcc -- A simple distributed compiler system
 *
 * Copyright (C) 2002, 2003, 2004 by Martin Pool <mbp@samba.org>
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

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>

#include <ctype.h>

#ifdef HAVE_FNMATCH_H
  #include <fnmatch.h>
#endif

#include <sys/time.h>
#include <time.h>
#include <limits.h>
#include <assert.h>

#include "distcc.h"
#include "trace.h"
#include "exitcode.h"
#include "util.h"
#include "snprintf.h"
#include "hosts.h"
#include "bulk.h"
#include "implicit.h"
#include "exec.h"
#include "where.h"
#include "lock.h"
#include "timeval.h"
#include "compile.h"
#include "include_server_if.h"
#include "emaillog.h"
#include "dotd.h"
#include "pathsafety.h"
#include "split_dwarf.h"

/*
 * What: Selects include scanning instead of compilation.
 * Why: Include-only callers need header paths, not objects.
 */
int dcc_scan_includes = 0;

static const char *const include_server_port_suffix = "/socket";
static const char *const discrepancy_suffix = "/discrepancy_counter";

/*
 * What: Penalizes a failed host and releases its locks.
 * Why: Retries must leave both slots available.
 */
static void bad_host(struct dcc_hostdef *host, int *cpu_lock_fd , int *local_cpu_lock_fd)
{
   if (host)
       dcc_disliked_host(host);

   if (*cpu_lock_fd != -1) {
       dcc_unlock(*cpu_lock_fd);
       *cpu_lock_fd = -1;
   }
   if (*local_cpu_lock_fd != -1) {
       dcc_unlock(*local_cpu_lock_fd);
       *local_cpu_lock_fd = -1;
   }
}

/*
 * What: Returns the configured pump discrepancy limit.
 * Why: The default must match the value in pump.in.
 */
static int dcc_get_max_discrepancies_before_demotion(void)
{
    static const int default_setting = 1;
    static int current_setting = 0;

    if (current_setting > 0)
        return current_setting;

    const char *user_setting = getenv("DISTCC_MAX_DISCREPANCY");
    if (user_setting) {
        int parsed_user_setting = atoi(user_setting);
        if (parsed_user_setting <= 0) {
            rs_log_error("Bad DISTCC_MAX_DISCREPANCY value: %s", user_setting);
            exit(EXIT_BAD_ARGUMENTS);
        }
        current_setting = parsed_user_setting;
    } else {
        current_setting = default_setting;
    }
    return current_setting;
}

/*
 * What: Derives the counter path from the pump socket.
 * Why: Jobs in one pump session share the counter.
 */
int dcc_discrepancy_filename(char **filename)
{
    const char *include_server_port = getenv("INCLUDE_SERVER_PORT");
    *filename = NULL;
    if (include_server_port == NULL) {
        return 0;
    } else if (str_endswith(include_server_port_suffix,
                            include_server_port)) {
        int delta = strlen(discrepancy_suffix) -
            strlen(include_server_port_suffix);
        assert (delta > 0);
        size_t include_server_port_len = strlen(include_server_port);
        *filename = malloc(include_server_port_len + 1 + delta);
        if (!*filename) {
            rs_log_error("failed to allocate space for filename");
            return EXIT_OUT_OF_MEMORY;
        }
        memcpy(*filename, include_server_port, include_server_port_len);
        int slash_pos = include_server_port_len
                        - strlen(include_server_port_suffix);
        assert((*filename)[slash_pos] == '/');
        size_t discrepancy_suffix_len = strlen(discrepancy_suffix);
        memcpy(*filename + slash_pos, discrepancy_suffix, discrepancy_suffix_len);
        (*filename)[slash_pos + discrepancy_suffix_len] = '\0';
        return 0;
    } else
        return 0;
}


/*
 * What: Reads the pump discrepancy count as a file length.
 * Why: Each recorded byte represents one discrepancy.
 */
static int dcc_read_number_discrepancies(const char *discrepancy_filename)
{
    if (!discrepancy_filename) return 0;
    struct stat stat_record;
    if (stat(discrepancy_filename, &stat_record) == 0) {
        size_t size = stat_record.st_size;
        /*
         * What: Uses only representable positive counts.
         * Why: Other lengths map to a saturated count.
         */
        if ((((size_t) (int) size) == size) &&
            ((int) size) > 0)
            return ((int) size);
        else
            return INT_MAX;
    } else
        return 0;
}


/*
 * What: Appends a discrepancy and warns at the limit.
 * Why: Other jobs use the shared count to demote pump mode.
 */
static int dcc_note_discrepancy(const char *discrepancy_filename)
{
    FILE *discrepancy_file;
    int fd;
    if (!discrepancy_filename) return 0;
    /*
     * What: Opens the discrepancy file with mode 0600.
     * Why: Only the invoking user needs this counter.
     * From: #157 #158
     */
    fd = open(discrepancy_filename, O_WRONLY|O_APPEND|O_CREAT, 0600);
    if (fd == -1 || !(discrepancy_file = fdopen(fd, "a"))) {
        rs_log_error("failed to open discrepancy_filename file: %s: %s",
                     discrepancy_filename,
                     strerror(errno));
        if (fd != -1)
            close(fd);
        return EXIT_IO_ERROR;
    }
    if (fputc('@', discrepancy_file) == EOF) {
        rs_log_error("failed to write to discrepancy_filename file: %s",
                     discrepancy_filename);
        fclose(discrepancy_file);
        return EXIT_IO_ERROR;
    }
    /*
     * What: Checks whether the append reaches the limit.
     * Why: A shared count limits repeated warnings.
     */
    if (ftell(discrepancy_file) == 
        (long int)dcc_get_max_discrepancies_before_demotion()) {
        rs_log_warning("now using plain distcc, possibly due to "
                       "inconsistent file system changes during build");
    }
    fclose(discrepancy_file);
    return 0;
}


/*
 * What: Chooses client CPP when pump is unsuitable.
 * Why: The include server cannot model every input.
 */
static void dcc_perhaps_adjust_cpp_where_and_protover(
    char *input_fname,
    struct dcc_hostdef *host,
    char *discrepancy_filename)
{

    if (dcc_read_number_discrepancies(discrepancy_filename) >=
        dcc_get_max_discrepancies_before_demotion()) {
        host->cpp_where = DCC_CPP_ON_CLIENT;
        dcc_get_protover_from_features(host->compr,
                                       host->cpp_where,
                                       &host->protover);
    }

    if (dcc_is_preprocessed(input_fname)) {
        rs_log_warning("cannot use distcc_pump on already preprocessed file"
                       " (such as emitted by ccache)");
        host->cpp_where = DCC_CPP_ON_CLIENT;
        dcc_get_protover_from_features(host->compr,
                                       host->cpp_where,
                                       &host->protover);
    }
    /*
     * What: Checks for environment-supplied include paths.
     * Why: These paths are absent from compiler argv.
     */
    if (getenv("CPATH") || getenv("C_INCLUDE_PATH")
        || getenv("CPLUS_INCLUDE_PATH")) {
        rs_log_warning("cannot use distcc_pump with any of environment"
                       " variables CPATH, C_INCLUDE_PATH or CPLUS_INCLUDE_PATH"
                       " set, preprocessing locally");
        host->cpp_where = DCC_CPP_ON_CLIENT;
        dcc_get_protover_from_features(host->compr,
                                       host->cpp_where,
                                       &host->protover);
    }
}



/*
 * What: Reports a newer nonexcluded dependency.
 * Why: A stale .d file cannot explain this build.
 * From: #256 #257 #268
 */
int dcc_fresh_dependency_exists(const char *dotd_fname,
                                const char *exclude_pattern,
                                time_t reference_time,
                                char **result)
{
    struct stat stat_dotd;
    off_t dotd_fname_size = 0;
    FILE *fp;
    int c;
    int res;
    char *dep_name;

    *result = NULL;
    /*
     * What: Reads metadata from the opened file.
     * Why: Another path lookup may inspect a new inode.
     * From: #268
     */
    if ((fp = fopen(dotd_fname, "r")) == NULL) {
        rs_trace("could not open \"%s\": %s", dotd_fname, strerror(errno));
        return 0;
    }
    res = fstat(fileno(fp), &stat_dotd);
    if (res) {
        rs_trace("could not fstat \"%s\": %s", dotd_fname, strerror(errno));
        fclose(fp);
        return 0;
    }
    if (stat_dotd.st_mtime < reference_time) {
        rs_trace("old dotd file \"%s\"", dotd_fname);
        fclose(fp);
        return 0;
    }
    dotd_fname_size = stat_dotd.st_size;
    if ((off_t) (size_t) dotd_fname_size == dotd_fname_size) {
        /*
         * What: Reserves the final NUL byte.
         * Why: A writer may fill the measured buffer size.
         * From: #256 #257 #268
         */
        dep_name = malloc((size_t) dotd_fname_size + 1);
        if (!dep_name) {
            rs_log_error("failed to allocate space for dotd file");
            fclose(fp);
            return EXIT_OUT_OF_MEMORY;
        }
    } else {
        rs_trace("file \"%s\" is too big", dotd_fname);
        fclose(fp);
        return 0;
    }

    while ((c = getc(fp)) != EOF && c != ':');
    if (c != ':') goto return_0;

    while (c != EOF) {
        struct stat stat_dep;
        int i = 0;
        while ((c = getc(fp)) != EOF && (isspace(c) || c == '\\'));
        ungetc(c, fp);
        while ((c = getc(fp)) != EOF &&
               (!isspace(c) || c == '\\')) {
            if (i >= dotd_fname_size) {
                /*
                 * What: Rejects a token beyond the bound.
                 * Why: Writers can append to an open file.
                 * From: #256 #257 #268
                 */
                rs_log_error("not enough room for dependency name");
                goto return_0;
            }
            if (c == '\\') {
                /*
                 * What: Consumes a backslash-newline pair.
                 * Why: One entry can span two lines.
                 */
                if ((c = getc(fp)) != EOF)
                    if (c != '\n') ungetc(c, fp);
            }
            else dep_name[i++] = c;
        }
        if (i != 0) {
            dep_name[i] = '\0';
#ifdef HAVE_FNMATCH_H
            if (exclude_pattern == NULL ||
                fnmatch(exclude_pattern, dep_name, 0) == FNM_NOMATCH) {
#else
            /*
             * What: Keeps the glob argument referenced.
             * Why: Builds without fnmatch omit its check.
             */
            if (exclude_pattern == exclude_pattern) {
#endif
                rs_log_info("Checking dependency: %s", dep_name);
                res = stat(dep_name, &stat_dep);
                if (res) goto return_0;
                if (stat_dep.st_ctime >= reference_time) {
                    fclose(fp);
                    *result = realloc(dep_name, strlen(dep_name) + 1);
                    if (*result == NULL) {
                        rs_log_error("realloc failed");
                        return EXIT_OUT_OF_MEMORY;
                    }
                    return 0;
                }
            }
        }
    }
  return_0:
    fclose(fp);
    free(dep_name);
    return 0;
}


/*
 * What: Runs and waits for a compiler under its slot.
 * Why: The client must survive to clean up and log.
 */
static int dcc_compile_local(char *argv[],
                             char *input_name)
{
    pid_t pid;
    int ret;
    int status;

    dcc_note_execution(dcc_hostdef_local, argv);
    dcc_note_state(DCC_PHASE_COMPILE, input_name, "localhost", DCC_LOCAL);

    /*
     * What: Inherits the invoking process's streams.
     * Why: Local compiler calls may run in pipelines.
     */
    /*
     * What: Runs the local compiler without sandboxing.
     * Why: The job belongs to the invoking user.
     * From: #68 #171
     */
    if ((ret = dcc_spawn_child(argv, &pid, NULL, NULL, NULL,
                              0)) != 0)
        return ret;

    if ((ret = dcc_collect_child("cc", pid, &status, timeout_null_fd)))
        return ret;

    return dcc_critique_status(status, "compile", input_name,
                               dcc_hostdef_local, 1);
}


/*
 * What: Reports discrepancies and counts them.
 * Why: Changed inputs can explain a divergent result.
 */
static int dcc_please_send_email_after_investigation(
    const char *input_fname,
    const char *deps_fname,
    const char *discrepancy_filename) {

    int ret;
    char *fresh_dependency;
    const char *include_server_port = getenv("INCLUDE_SERVER_PORT");
    struct stat stat_port;
    rs_log_warning("remote compilation of '%s' failed, retried locally "
                   "and got a different result.", input_fname);
    if ((include_server_port != NULL) &&
        (stat(include_server_port, &stat_port)) == 0) {
        time_t build_start = stat_port.st_ctime;
        if (deps_fname) {
            /*
             * What: Reads the fresh-file exclusion glob.
             * Why: A build can update its generated files.
             */
            const char *exclude_pattern =
                getenv("DISTCC_EXCLUDE_FRESH_FILES");

            if ((ret = dcc_fresh_dependency_exists(deps_fname,
                                                   exclude_pattern,
                                                   build_start,
                                                   &fresh_dependency))) {
                return ret;
            }
            if (fresh_dependency) {
                rs_log_warning("file '%s', a dependency of %s, "
                               "changed during the build", fresh_dependency,
                               input_fname);
                free(fresh_dependency);
                return dcc_note_discrepancy(discrepancy_filename);
            }
        }
    }
    dcc_please_send_email();
    return dcc_note_discrepancy(discrepancy_filename);
}

#ifdef HAVE_FSTATAT
/*
 * What: Probes the resolved compiler's native family.
 * Why: Dispatchers can execute a family unlike their name.
 * From: #227 #398 #527
 */
int dcc_probe_is_clang(const char *path)
{
    int fds[2];
    pid_t pid;
    FILE *in;
    char buff[4096];
    int is_clang = -1;

    /*
     * What: Rejects relative and nonexecutable paths.
     * Why: Prior PATH lookup does not prove access now.
     * From: #227
     */
    if (path[0] != '/') {
        rs_log_warning("refusing to probe non-absolute compiler path '%s'",
                        path);
        return -1;
    }
    if (access(path, X_OK) != 0) {
        rs_log_warning("compiler path '%s' no longer executable, not probing: %s",
                        path, strerror(errno));
        return -1;
    }

    if (pipe(fds) == -1)
        return -1;

    pid = fork();
    if (pid == -1) {
        close(fds[0]);
        close(fds[1]);
        return -1;
    }

    if (pid == 0) {
        /*
         * What: Keeps probe-child failures in that child.
         * Why: A return would duplicate the distcc client.
         * From: #227
         */
        int devnull;

        close(fds[0]);
        dup2(fds[1], STDOUT_FILENO);
        dup2(fds[1], STDERR_FILENO);
        close(fds[1]);
        devnull = open("/dev/null", O_RDONLY);
        if (devnull != -1) {
            dup2(devnull, STDIN_FILENO);
            close(devnull);
        }
        execl(path, path, "--version", (char *) NULL);
        _exit(127);
    }

    close(fds[1]);
    in = fdopen(fds[0], "r");
    if (in == NULL) {
        close(fds[0]);
    } else {
        if (fgets(buff, sizeof(buff), in) != NULL)
            is_clang = (strstr(buff, "clang") != NULL) ? 1 : 0;
        fclose(in);
    }
    while (waitpid(pid, NULL, 0) == -1 && errno == EINTR)
        ;
    return is_clang;
}

/*
 * What: Rewrites generic cc or c++ to its compiler family.
 * Why: A remote generic name may resolve to another family.
 * From: #227
 */
static void dcc_rewrite_generic_compiler(char **argv)
{
    char linkbuf[MAXPATHLEN + 1], *link = NULL, *t;
    int ret, dir;
    ssize_t ssz;
    struct stat st;
    bool cpp = false;

    assert(argv);

    if (strcmp(argv[0], "cc") == 0)
        ;
    else if (strcmp(argv[0], "c++") == 0)
        cpp = true;
    else
        return;

    ret = dcc_which(cpp ? "c++" : "cc", &link);
    if (ret < 0)
        return;
    t = strrchr(link, '/');
    if (!t)
        return;
    *t = '\0';
    dir = open(link, O_RDONLY);
    if (dir < 0)
        return;
    *t = '/';
    ret = fstatat(dir, t + 1, &st, AT_SYMLINK_NOFOLLOW);
    if (ret < 0)
        return;
    if ((st.st_mode & S_IFMT) != S_IFLNK) {
        /*
         * What: Probes a nonsymlink dispatcher.
         * Why: A regular executable has no link target.
         * From: #227
         */
        int probed_is_clang = dcc_probe_is_clang(link);

        if (probed_is_clang < 0)
            return;
        free(argv[0]);
        argv[0] = strdup(probed_is_clang ? (cpp ? "clang++" : "clang")
                                          : (cpp ? "g++" : "gcc"));
        rs_trace("Rewriting '%s' to '%s'", cpp ? "c++" : "cc", argv[0]);
        return;
    }
    ssz = readlinkat(dir, t + 1, linkbuf, sizeof(linkbuf) - 1);
    if (ssz < 0)
        return;
    linkbuf[ssz] = '\0';
    fstatat(dir, linkbuf, &st, AT_SYMLINK_NOFOLLOW);
    if ((st.st_mode & S_IFMT) == S_IFLNK) {
        /*
         * What: Follows Debian's alternatives link.
         * Why: The first link can name the selector.
         * From: #13 #24
         */
        if (strcmp(linkbuf, cpp ? "/etc/alternatives/c++" : "/etc/alternatives/cc") == 0) {
            char m[MAXPATHLEN + 1];

            m[0] = '\0';
            strcpy(m, linkbuf);

            ssz = readlinkat(dir, m, linkbuf, sizeof(linkbuf) - 1);
            if (ssz < 0)
                return;
            linkbuf[ssz] = '\0';
        }
    }
    ret = faccessat(dir, linkbuf, X_OK, 0);
    if (ret < 0)
        return;

    if (        cpp && strcmp(strrchr(linkbuf, '/') ? strrchr(linkbuf, '/') + 1 : linkbuf, "clang++") == 0) {
        free(argv[0]);
        argv[0] = strdup("clang++");
        rs_trace("Rewriting '%s' to '%s'", "c++", "clang++");
    } else if (   cpp && strcmp(strrchr(linkbuf, '/') ? strrchr(linkbuf, '/') + 1 : linkbuf, "g++") == 0) {
        free(argv[0]);
        argv[0] = strdup("g++");
        rs_trace("Rewriting '%s' to '%s'", "c++", "g++");
    } else if (!cpp && strcmp(strrchr(linkbuf, '/') ? strrchr(linkbuf, '/') + 1 : linkbuf, "clang") == 0) {
        free(argv[0]);
        argv[0] = strdup("clang");
        rs_trace("Rewriting '%s' to '%s'", "cc", "clang");
    } else if (!cpp && strcmp(strrchr(linkbuf, '/') ? strrchr(linkbuf, '/') + 1 : linkbuf, "gcc") == 0) {
        free(argv[0]);
        argv[0] = strdup("gcc");
        rs_trace("Rewriting '%s' to '%s'", "cc", "gcc");
    } else
        return;
}
#endif


/*
 * What: Adds the native target to verified Clang jobs.
 * Why: A lookalike wrapper can run GCC instead.
 * From: #78 #227 #281
 */
static void dcc_add_clang_target(char **argv)
{
    const char *target = NATIVE_COMPILER_TRIPLE;
    const char *base = dcc_find_basename(argv[0]);

    if (strcmp(base, "clang") == 0 || strncmp(base, "clang-", strlen("clang-")) == 0 ||
        strcmp(base, "clang++") == 0 || strncmp(base, "clang++-", strlen("clang++-")) == 0)
        ;
    else
        return;

#ifdef HAVE_FSTATAT
    if (base != argv[0]) {
        const char *probe_path = argv[0];
        char resolved[MAXPATHLEN + 1];

        if (argv[0][0] != '/') {
            /*
             * What: Resolves the compiler directory only.
             * Why: The final name selects dispatch mode.
             * From: #78 #227 #281
             */
            size_t dirlen = (size_t) (base - argv[0]);
            char dirbuf[MAXPATHLEN + 1];
            char resolved_dir[MAXPATHLEN + 1];

            if (dirlen > 0 && dirlen < sizeof(dirbuf)) {
                memcpy(dirbuf, argv[0], dirlen);
                dirbuf[dirlen] = '\0';
                if (realpath(dirbuf, resolved_dir) != NULL &&
                    snprintf(resolved, sizeof(resolved), "%s/%s",
                             resolved_dir, base) < (int) sizeof(resolved))
                    probe_path = resolved;
            }
        }
        if (dcc_probe_is_clang(probe_path) != 1) {
            /*
             * What: Omits the target on a failed probe.
             * Why: The pathname can mask another driver.
             * From: #78 #227 #281
             */
            return;
        }
    }
#else
    if (base != argv[0]) {
        /*
         * What: Skips qualified names without probes.
         * Why: This build cannot verify their backend.
         * From: #78 #227 #281
         */
        return;
    }
#endif

    /*
     * What: Preserves either explicit target spelling.
     * Why: User targets override the default triple.
     */
    if (dcc_argv_search(argv, "-target"))
        return;

    if (dcc_argv_startswith(argv, "--target"))
        return;

    rs_log_info("Adding '-target %s' to support clang cross-compilation.",
                target);
    dcc_argv_append(argv, strdup("-target"));
    dcc_argv_append(argv, strdup(target));
}

/*
 * What: Looks up a target-prefixed GCC executable.
 * Why: The prefix selects the target without a driver flag.
 * From: #78 #281
 */
static int dcc_gcc_rewrite_fqn(char **argv)
{
    const char *target_with_vendor = NATIVE_COMPILER_TRIPLE;
    const char *base = dcc_find_basename(argv[0]);
    char *newcmd, *t, *path;
    int pathlen = 0;
    int newcmd_len = 0;

    if (strcmp(base, "gcc") == 0 || strncmp(base, "gcc-", strlen("gcc-")) == 0 ||
        strcmp(base, "g++") == 0 || strncmp(base, "g++-", strlen("g++-")) == 0)
        ;
    else
        return -ENOENT;


    /*
     * What: Bounds formatting of the prefixed name.
     * Why: The write must use the allocation limit.
     * From: #78 #281
     */
    newcmd_len = strlen(target_with_vendor) + 1 + strlen(base) + 1;
    newcmd = malloc(newcmd_len);
    if (!newcmd)
        return -ENOMEM;
    snprintf(newcmd, newcmd_len, "%s-%s", target_with_vendor, base);

    /*
     * What: Searches beside an explicitly named compiler.
     * Why: PATH might select a different toolchain.
     * From: #78 #281
     */
    if (base != argv[0]) {
        size_t dirlen = (size_t) (base - argv[0]);
        int dirbinlen = (int) dirlen + newcmd_len;
        char *dirbin = malloc(dirbinlen);

        if (!dirbin) {
            free(newcmd);
            return -ENOMEM;
        }
        memcpy(dirbin, argv[0], dirlen);
        memcpy(dirbin + dirlen, newcmd, newcmd_len);
        if (access(dirbin, X_OK) == 0) {
            rs_log_info("Re-writing call to '%s' to '%s' to support cross-compilation.",
                        argv[0], dirbin);
            free(argv[0]);
            free(newcmd);
            argv[0] = dirbin;
            return 0;
        }
        free(dirbin);
        free(newcmd);
        return -ENOENT;
    }

    /*
     * What: Reads PATH for bare-name compiler lookup.
     * Why: Qualified compiler names don't use PATH.
     * From: #78 #281
     */
    path = getenv("PATH");
    if (!path) {
        free(newcmd);
        return -ENOENT;
    }
    do {
        int binname_len = strlen(path) + 1 + strlen(newcmd) + 1;
        char binname[binname_len];
        int r;

        /*
         * What: Finds the separator without strchrnul().
         * Why: The final PATH entry may not end in a colon.
         */
        t = strchr(path, ':');
        if (!t)
            t = path + strlen(path);
        pathlen = t - path;
        if (*path == '\0')
            break;
        strncpy(binname, path, pathlen);
        binname[pathlen] = '\0';
        snprintf(binname + pathlen, binname_len - pathlen, "/%s", newcmd);
        r = access(binname, X_OK);
        if (r < 0)
            continue;
        rs_log_info("Re-writing call to '%s' to '%s' to support cross-compilation.",
                    argv[0], newcmd);
        free(argv[0]);
        argv[0] = newcmd;
        return 0;
    } while ((path += pathlen + 1));
    free(newcmd);
    return -ENOENT;
}

/*
 * What: Selects the host-retry limit for this build.
 * Why: Without backoff a failed host can be reused.
 * From: #434 #438
 */
static int dcc_get_max_retries(void)
{
    if (dcc_backoff_is_enabled()) {
        /*
         * What: Allows unlimited retries with backoff.
         * Why: Backoff excludes hosts after a failure.
         * From: #434 #438
         */
	return 0;
    } else {
	return 3;
    }
}

/*
 * What: Detects -MD or -MMD inside a -Wp option.
 * Why: CPP names its target without the output path.
 */
static int dcc_wp_sets_dotd(char **argv)
{
    int i;

    for (i = 0; argv[i]; i++) {
        if (str_startswith("-Wp,", argv[i]) &&
            (strstr(argv[i], ",-MD,") || strstr(argv[i], ",-MMD,")))
            return 1;
    }
    return 0;
}

/*
 * What: Dispatches compiler argv and returns status.
 * Why: Transport and compiler results are distinct.
 */
static int
dcc_build_somewhere(char *argv[],
                    int sg_level,
                    int *status)
{
    char *input_fname = NULL, *output_fname, *cpp_fname, *deps_fname = NULL;
    char **files;
    char **server_side_argv = NULL;
    char **localcpp_server_argv = NULL;
    char **remotecpp_server_argv = NULL;
    char **localcpp_argv = NULL;
    char *server_stderr_fname = NULL;
    int cpp_owns_dotd;
    int needs_dotd = 0;
    int sets_dotd_target = 0;
    pid_t cpp_pid = 0;
    int cpu_lock_fd = -1, local_cpu_lock_fd = -1;
    int ret;
    int remote_ret = 0;
    int retry_count = 0, max_retries, remote_unsupported = 0;
    struct dcc_hostdef *host = NULL;
    char *discrepancy_filename = NULL;
    char **new_argv;
    struct dcc_debug_options debug;

    max_retries = dcc_get_max_retries();

    cpp_owns_dotd = dcc_wp_sets_dotd(argv);
    if ((ret = dcc_expand_preprocessor_options(&argv)) != 0)
        goto clean_up;

    if ((ret = dcc_discrepancy_filename(&discrepancy_filename)))
        goto clean_up;
    if (discrepancy_filename && !dcc_sane_env_path(discrepancy_filename)) {
        rs_log_warning("ignoring malformed discrepancy filename derived "
                        "from INCLUDE_SERVER_PORT");
        free(discrepancy_filename);
        discrepancy_filename = NULL;
    }

    /*
     * What: Runs recursive invocations locally.
     * Why: They must not reacquire the caller's slot.
     */
    if (sg_level)
        goto run_local;



    /*
     * What: Scans argv before testing remote eligibility.
     * Why: Local-only jobs can carry client options.
     */
    ret = dcc_scan_args_debug(argv, &input_fname, &output_fname,
                              &new_argv, &debug);
    dcc_free_argv(argv);
    argv = new_argv;
    if (!getenv("DISTCC_NO_REWRITE_CROSS")) {
#ifdef HAVE_FSTATAT
        dcc_rewrite_generic_compiler(new_argv);
#endif
        dcc_add_clang_target(new_argv);
        dcc_gcc_rewrite_fqn(new_argv);
    }
    if (ret != 0) {
        goto lock_local;
    }

#if 0
    /*
     * What: Leaves startup state reporting disabled.
     * Why: Startup is too brief to sample usefully.
     */
    dcc_note_state(DCC_PHASE_STARTUP, input_fname, NULL);
#endif
    if ((ret = dcc_make_tmpnam("distcc_server_stderr", ".txt",
                               &server_stderr_fname))) {
        /*
         * What: Falls back if the stderr spool cannot open.
         * Why: Remote compiler diagnostics need that spool.
         */
        goto fallback;
    }

    /*
     * What: Locks the remote slot before the local slot.
     * Why: Fixed lock order avoids a pump deadlock.
     */

  choose_host:
    if ((ret = dcc_pick_host_from_list_and_lock_it(&host, &cpu_lock_fd)) != 0) {
        goto fallback;
    }
    if (host->mode == DCC_MODE_LOCAL) {
        /*
         * What: Uses the selected localhost slot directly.
         * Why: Host selection already acquired that slot.
         */
        goto run_local;
    }

    if (!dcc_is_preprocessed(input_fname)) {
        /*
         * What: Locks a slot before CPP or scanning.
         * Why: Both paths consume CPU on the client.
         */
        if ((ret = dcc_lock_local_cpp(&local_cpu_lock_fd)) != 0) {
            goto fallback;
        }
    }

    if (host->cpp_where == DCC_CPP_ON_SERVER) {
        dcc_perhaps_adjust_cpp_where_and_protover(input_fname, host,
                                                  discrepancy_filename);
    }
    if (dcc_scan_includes) {
        ret = dcc_approximate_includes(host, argv);
        goto unlock_and_clean_up;
    }
    if (host->cpp_where == DCC_CPP_ON_SERVER) {
        if ((ret = dcc_talk_to_include_server(argv, &files))) {
            /*
             * What: Switches to CPP on the client.
             * Why: The host also stores job protocol.
             */
            rs_log_warning("failed to get includes from include server, "
                           "preprocessing locally");
            if (dcc_getenv_bool("DISTCC_TESTING_INCLUDE_SERVER", 0))
                dcc_exit(ret);
            host->cpp_where = DCC_CPP_ON_CLIENT;
            dcc_get_protover_from_features(host->compr,
                                           host->cpp_where,
                                           &host->protover);
        } else if (local_cpu_lock_fd != -1) {
            /*
             * What: Releases the include-scan slot.
             * Why: Only remote work remains after scanning.
             */
            dcc_unlock(local_cpu_lock_fd);
            local_cpu_lock_fd = -1;
        }

    }

    if (host->cpp_where == DCC_CPP_ON_CLIENT) {
        files = NULL;

        /*
         * What: Reuses the CPP argv across failed hosts.
         * Why: Its dependency options never change.
         */
        if (localcpp_argv == NULL && !cpp_owns_dotd) {
            if ((ret = dcc_dotd_cpp_args(argv, output_fname, &localcpp_argv)))
                goto fallback;
        }

        if ((ret = dcc_cpp_maybe(localcpp_argv ? localcpp_argv : argv,
                                 input_fname, &cpp_fname, &cpp_pid) != 0))
            goto fallback;

        /*
         * What: Reuses stripped argv across failed hosts.
         * Why: The client-CPP vector borrows its strings.
         * From: #552
         */
        if (localcpp_server_argv == NULL) {
            if ((ret = dcc_strip_local_args(argv, &localcpp_server_argv)))
                goto fallback;
        }
        server_side_argv = localcpp_server_argv;
    } else {
        cpp_fname = NULL;
        cpp_pid = 0;
#ifdef HAVE_SPLIT_DWARF_PUMP
        /*
         * What: Enables DDWO for external .dwo jobs.
         * Why: Ordinary pump jobs retain their legacy wire.
         * From: #398 #527
         */
        if (debug.split_mode == DCC_SPLIT_DWARF_EXTERNAL)
            host->protover = dcc_split_dwarf_upgrade_protover(host->protover);
#endif
        /*
         * What: Reuses the pump argv copy on another host.
         * Why: The pump vector owns its duplicated strings.
         * From: #552
         */
        if (remotecpp_server_argv == NULL) {
            char *dotd_target = NULL;
            dcc_get_dotd_info(argv, output_fname, &deps_fname, &needs_dotd,
                              &sets_dotd_target, &dotd_target);
            if (deps_fname && !dcc_sane_env_path(deps_fname)) {
                rs_log_warning("ignoring malformed dependency filename "
                                "derived from -MF/DEPENDENCIES_OUTPUT");
                free(deps_fname);
                deps_fname = NULL;
                needs_dotd = 0;
            }
            if ((ret = dcc_copy_argv(argv, &remotecpp_server_argv, 2)))
                goto fallback;
            if (needs_dotd && !sets_dotd_target) {
               /*
                * What: Quotes the default target, not the environment's.
                * Why: The driver passes its own default via -MQ.
                */
               dcc_argv_append(remotecpp_server_argv,
                               strdup(dotd_target ? "-MT" : "-MQ"));
               dcc_argv_append(remotecpp_server_argv,
                               strdup(dotd_target ? dotd_target : output_fname));
            }
        }
        server_side_argv = remotecpp_server_argv;
    }
    if ((ret = dcc_compile_remote(server_side_argv,
                                  &debug, input_fname,
                                  cpp_fname,
                                  files,
                                  output_fname,
                                  needs_dotd ? deps_fname : NULL,
                                  server_stderr_fname,
                                  cpp_pid, local_cpu_lock_fd,
                  host, status, &remote_unsupported)) != 0) {

        if (remote_unsupported) {
        /*
         * What: Runs unsupported directives locally.
         * Why: An incbin file can exist only on the client.
         */
	    goto fallback_unsupported;
	}

        /*
         * What: Clears the local slot after remote error.
         * Why: The remote call released the CPP lock.
         */
        local_cpu_lock_fd = -1;
        bad_host(host, &cpu_lock_fd, &local_cpu_lock_fd);
        retry_count++;
        if (max_retries == 0 || retry_count < max_retries)
            goto choose_host;
        else {
            rs_log_warning("Couldn't find a host in %d attempts, retrying locally",
                           retry_count);
            goto fallback;
	}
    }
    /*
     * What: Clears the slot after remote completion.
     * Why: The remote call released the CPP lock.
     */
    local_cpu_lock_fd = -1;

    dcc_enjoyed_host(host);

    dcc_unlock(cpu_lock_fd);
    cpu_lock_fd = -1;

    ret = dcc_critique_status(*status, "compile", input_fname, host, 1);
    if (ret == 0) {
        /*
         * What: Replays warnings on compile success.
         * Why: Warnings still need to reach the user.
         */
        if ((dcc_copy_file_to_fd(server_stderr_fname, STDERR_FILENO))) {
            rs_log_warning("Could not show server-side errors");
            goto fallback;
        }
        goto clean_up;
    }
    if (ret < 128) {
        /*
         * What: Handles an ordinary compiler failure.
         * Why: A local retry distinguishes remote faults.
         */
        if (getenv("DISTCC_SKIP_LOCAL_RETRY")) {
            /*
             * What: Keeps server errors without retry.
             * Why: No local compile can recreate them.
             */
            if ((dcc_copy_file_to_fd(server_stderr_fname, STDERR_FILENO))) {
                rs_log_warning("remote compilation of '%s' failed",\
                               input_fname);
                rs_log_warning("Could not show server-side errors, retrying locally");
                goto fallback;
            }
            goto clean_up;
        } else {
            rs_log_warning("remote compilation of '%s' failed, retrying locally",
                           input_fname);
            remote_ret = ret;
            goto fallback;
        }
    }


  fallback:
    bad_host(host, &cpu_lock_fd, &local_cpu_lock_fd);

    if (!dcc_getenv_bool("DISTCC_FALLBACK", 1)) {
        rs_log_error("failed to distribute and fallbacks are disabled");
        /*
         * What: Shows server errors when fallback is off.
         * Why: No local compiler will repeat the errors.
         */
        if ((dcc_copy_file_to_fd(server_stderr_fname, STDERR_FILENO))) {
            rs_log_error("Could not print error messages from '%s'",
                         server_stderr_fname);
        }
        goto clean_up;
    }


    if (host) {
        rs_log(RS_LOG_WARNING|RS_LOG_NONAME,
               "failed to distribute %s to %s, running locally instead",
               input_fname ? input_fname : "(unknown)",
               host->hostdef_string);
    } else {
        rs_log_warning("failed to distribute, running locally instead");
    }

    fallback_unsupported:
    if (remote_unsupported) {
        rs_log_warning("%s: can't distribute due to unsupported directives, running locally",
                       input_fname ? input_fname : "(unknown)");
    }

  lock_local:
    dcc_read_localslots_configuration();
    if (ret == EXIT_LOCAL_CPP) {
        dcc_lock_local_cpp(&local_cpu_lock_fd);
    } else {
        dcc_lock_local(&cpu_lock_fd);
    }

  run_local:
    ret = dcc_compile_local(argv, input_fname);
    if (remote_ret != 0) {
        if (remote_ret != ret) {
            /*
             * What: Investigates differing exit statuses.
             * Why: Input changes can explain a discrepancy.
             */
            (void) dcc_please_send_email_after_investigation(
                input_fname,
                deps_fname,
                discrepancy_filename);
        } else if (host) {
            /*
             * What: Clears backoff after matching errors.
             * Why: Local failure confirms the remote error.
             */
            dcc_enjoyed_host(host);
        }
    }

  unlock_and_clean_up:
    if (cpu_lock_fd != -1) {
        dcc_unlock(cpu_lock_fd);
        cpu_lock_fd = -1;
    }
    /*
     * What: Releases the include-only local slot.
     * Why: That path can finish without a remote compile.
     */
    if (local_cpu_lock_fd != -1) {
        dcc_unlock(local_cpu_lock_fd);
        local_cpu_lock_fd = -1;
    }

  clean_up:
    dcc_free_argv(argv);
    if (remotecpp_server_argv != NULL) {
        dcc_free_argv(remotecpp_server_argv);
    }
    if (localcpp_server_argv != NULL) {
        free(localcpp_server_argv);
    }
    if (localcpp_argv != NULL) {
        dcc_free_argv(localcpp_argv);
    }
    free(discrepancy_filename);
    return ret;
}

/*
 * What: Runs a timed compile and consumes its argv.
 * Why: Timing surrounds remote retries and local fallback.
 */
int dcc_build_somewhere_timed(char *argv[],
                              int sg_level,
                              int *status)
{
    struct timeval before, after, delta;
    int ret;

    if (gettimeofday(&before, NULL))
        rs_log_warning("gettimeofday failed");

    ret = dcc_build_somewhere(argv, sg_level, status);

    if (gettimeofday(&after, NULL)) {
        rs_log_warning("gettimeofday failed");
    } else {
        timeval_subtract(&delta, &after, &before);

        rs_log(RS_LOG_INFO|RS_LOG_NONAME,
               "elapsed compilation time %lld.%06lds",
               (long long) delta.tv_sec, (long) delta.tv_usec);
    }

    return ret;
}
