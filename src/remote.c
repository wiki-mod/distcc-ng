/* -*- c-file-style: "java"; indent-tabs-mode: nil; tab-width: 4; fill-column: 78 -*-
 *
 * distcc -- A simple distributed compiler system
 *
 * Copyright (C) 2002, 2003, 2004 by Martin Pool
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

/*
 * What: Implements client requests to remote compilers.
 * Why: Transport and subprocess status are handled here.
 */


#include <config.h>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>

#include <sys/types.h>
#include <sys/time.h>
#include <sys/param.h>

#include "distcc.h"
#include "trace.h"
#include "rpc.h"
#include "exitcode.h"
#include "util.h"
#include "clinet.h"
#include "hosts.h"
#include "exec.h"
#include "lock.h"
#include "compile.h"
#include "bulk.h"
#include "snprintf.h"
#include "split_dwarf.h"
#ifdef HAVE_GSSAPI
#include "auth.h"

/*
 * What: Retain the client GSSAPI context.
 * Why: Authentication and teardown share its handle.
 */
extern gss_ctx_id_t distcc_ctx_handle;
#endif

/*
 * What: Track network and SSH child lifecycle separately.
 * Why: Failed CPP may leave a connection or child active.
 */

/*
 * What: Open the selected TCP or SSH connection.
 * Why: SSH may provide different read and write pipes.
 */
static int dcc_remote_connect(struct dcc_hostdef *host,
                              int *to_net_fd,
                              int *from_net_fd,
                              pid_t *ssh_pid)
{
    int ret;

    if (host->mode == DCC_MODE_TCP) {
        *ssh_pid = 0;
        if ((ret = dcc_connect_by_name(host->hostname, host->port,
                                       to_net_fd)) != 0)
            return ret;
        *from_net_fd = *to_net_fd;
        return 0;
    } else if (host->mode == DCC_MODE_SSH) {
        if ((ret = dcc_ssh_connect(NULL, host->user, host->hostname,
                                   host->ssh_command,
                                   from_net_fd, to_net_fd,
                                   ssh_pid)))
            return ret;
        return 0;
    } else {
        rs_log_crit("impossible host mode");
        return EXIT_DISTCC_FAILED;
    }
}


/*
 * What: Collect the local preprocessor status.
 * Why: Compiler failure differs from a transport failure.
 */
static int dcc_wait_for_cpp(pid_t cpp_pid,
                            int *status,
                            const char *input_fname)
{
    int ret;

    if (cpp_pid) {
        dcc_note_state(DCC_PHASE_CPP, NULL, NULL, DCC_LOCAL);

        if ((ret = dcc_collect_child("cpp", cpp_pid, status, timeout_null_fd)))
            return ret;

        /*
         * What: Report the preprocessor's exit status.
         * Why: Retrying the same failed local CPP does not help.
         */
        if (dcc_critique_status(*status, "cpp", input_fname, dcc_hostdef_local, 0))
            return 0;
    }
    return 0;
}


#ifdef HAVE_FSTATAT
/*
 * What: Adds a Clang debug directory when none was given.
 * Why: A client-side CPP request carries no CWD token.
 * From: #398, #527
 */
static int dcc_split_clang_cwd_arg(const char *compiler, const char *cwd,
                                  char **flag)
{
    char *path = NULL;
    int is_clang;

    if (compiler[0] == '/') {
        is_clang = dcc_probe_is_clang(compiler);
    } else {
        if (strchr(compiler, '/')) {
            if (checked_asprintf(&path, "%s/%s", cwd, compiler) < 0)
                return EXIT_OUT_OF_MEMORY;
        } else if (dcc_which(compiler, &path) < 0) {
            return 0;
        }
        is_clang = dcc_probe_is_clang(path);
        free(path);
    }

    if (is_clang == 1 &&
        checked_asprintf(flag, "-fdebug-compilation-dir=%s", cwd) < 0)
        return EXIT_OUT_OF_MEMORY;
    return 0;
}
#endif

/*
 * What: Send the compile command over an open connection.
 * Why: Only server-side CPP carries a separate CWD token.
 */
static int
dcc_send_header(int net_fd,
                char **argv,
                struct dcc_hostdef *host,
                const char *output,
                const struct dcc_debug_options *debug)
{
    char **split_argv = NULL;
    int ret;

    if (host->protover == DCC_VER_4000) {
        int use_absolute = output[0] != '/' &&
            debug->split_mode != DCC_SPLIT_DWARF_NONE;
        int needs_comp_dir = debug->has_debug_flags &&
                             !debug->has_compilation_dir;
        char cwd[MAXPATHLEN + 1], *absolute = NULL, *cwd_arg = NULL;

        if (use_absolute || needs_comp_dir) {
            if (!getcwd(cwd, sizeof(cwd))) {
                rs_log_error("failed to obtain client working directory: %s",
                             strerror(errno));
                return EXIT_IO_ERROR;
            }
#ifdef HAVE_FSTATAT
            if (needs_comp_dir &&
                (ret = dcc_split_clang_cwd_arg(argv[0], cwd, &cwd_arg)))
                return ret;
#endif
            if (use_absolute || cwd_arg) {
                ret = dcc_copy_argv(argv, &split_argv, cwd_arg ? 1 : 0);
                if (!ret && cwd_arg)
                    dcc_argv_append(split_argv, cwd_arg);
                else
                    free(cwd_arg);
                if (ret)
                    goto done;
            }
            if (use_absolute) {
                /* What: Send the absolute split-debug output path.
                 * Why: Protocol 4000 has no client CWD token.
                 * From: #398, #527 */
                if (checked_asprintf(&absolute, "%s/%s", cwd, output) < 0) {
                    ret = EXIT_OUT_OF_MEMORY;
                    goto done;
                }
                ret = dcc_set_output(split_argv, absolute);
                free(absolute);
                if (ret)
                    goto done;
            }
        }
    }

    tcp_cork_sock(net_fd, 1);

    if ((ret = dcc_x_req_header(net_fd, host->protover)))
        goto done;
    if (host->cpp_where == DCC_CPP_ON_SERVER) {
        if ((ret = dcc_x_cwd(net_fd)))
            goto done;
    }
    ret = dcc_x_argv(net_fd, "ARGC", "ARGV", split_argv ? split_argv : argv);

done:
    if (split_argv)
        dcc_free_argv(split_argv);
    return ret;
}

/*
 * What: Check preprocessed input for local assembler files.
 * Why: A remote compiler cannot read client-only inputs.
 */
static int
dcc_check_unsupported_directives(const char *cpp_fname, const char *input_fname)
{
    FILE *cpp_f = NULL;
    char *line = NULL;
    size_t len = 0;
    ssize_t bytes_read = 0;
    int ret = 0;

    cpp_f = fopen(cpp_fname, "r");
    if (!cpp_f) {
        rs_log_warning("failed to open preprocessed source %s", input_fname);
	goto out;
    }

    /*
     * What: Clear errno before reading preprocessed input.
     * Why: A stale socket error can be mistaken for getline I/O.
     */
    errno = 0;
    while ((bytes_read = getline(&line, &len, cpp_f)) != -1) {
        if (strstr(line, ".incbin \\\"") || strstr(line, ".incbin \"")) {
	    rs_log_info("Found unsupported .incbin directive, compiling locally.");
	    ret = 1;
	    goto out;
	}
    }

    /*
     * What: Distinguish read failure from normal EOF.
     * Why: Some getline implementations set errno, not ferror.
     */
    if (bytes_read < 0 && (ferror(cpp_f) || errno != 0))
        rs_log_warning("%s: getline failed: %s (%d), file %s", __func__, strerror(errno), errno, cpp_fname);
out:
    if (line)
	free(line);
    if (cpp_f)
        fclose(cpp_f);
    return ret;
}


/*
 * What: Build an object through the remote compiler.
 * Why: A separate status reports failure of the compiler.
 */
int dcc_compile_remote(char **argv,
                       const struct dcc_debug_options *debug,
                       char *input_fname,
                       char *cpp_fname,
                       char **files,
                       char *output_fname,
                       char *deps_fname,
                       char *server_stderr_fname,
                       pid_t cpp_pid,
                       int local_cpu_lock_fd,
                       struct dcc_hostdef *host,
                       int *status,
                       int *unsupported)
{
    int to_net_fd = -1, from_net_fd = -1;
    int ret;
    pid_t ssh_pid = 0;
    int ssh_status;
    off_t doti_size;
    struct timeval before, after;
    unsigned int n_files;

    if (gettimeofday(&before, NULL))
        rs_log_warning("gettimeofday failed");

    dcc_note_execution(host, argv);
    dcc_note_state(DCC_PHASE_CONNECT, input_fname, host->hostname, DCC_REMOTE);


    *status = 0;
    if ((ret = dcc_remote_connect(host, &to_net_fd, &from_net_fd, &ssh_pid)))
        goto out;

#ifdef HAVE_GSSAPI
    if(host->authenticate) {
        rs_log_info("Performing authentication.");

        if ((ret = dcc_gssapi_perform_requested_security(host, to_net_fd, from_net_fd)) != 0) {
            rs_log_crit("Failed to perform authentication.");
            goto out;
        }

        /*
         * What: Release the authenticated GSSAPI context.
         * Why: No later request data uses the authentication handle.
         */
        dcc_gssapi_delete_ctx(&distcc_ctx_handle);
    } else {
        rs_log_info("No authentication requested.");
    }
#endif

    dcc_note_state(DCC_PHASE_SEND, NULL, NULL, DCC_REMOTE);

    if (host->cpp_where == DCC_CPP_ON_SERVER) {
        if ((ret = dcc_send_header(to_net_fd, argv, host, output_fname, debug))) {
          goto out;
        }

        n_files = dcc_argv_len(files);
        if ((ret = dcc_x_many_files(to_net_fd, n_files, files))) {
            goto out;
        }
    } else {
        /*
         * What: Send the header for client-side preprocessing.
         * Why: The preprocessor's output follows the request header.
         */

        if ((ret = dcc_send_header(to_net_fd, argv, host, output_fname, debug)))
            goto out;

        if ((ret = dcc_wait_for_cpp(cpp_pid, status, input_fname)))
            goto out;

        /*
         * What: Release the local CPU slot after preprocessing.
         * Why: Other clients can use it during the remote compile.
         */
        if (local_cpu_lock_fd != -1) {
            dcc_unlock(local_cpu_lock_fd);
            local_cpu_lock_fd = -1;
        }

        if (*status != 0)
            goto out;

        if ((ret = dcc_x_file(to_net_fd, cpp_fname, "DOTI", host->compr,
                              &doti_size)))
            goto out;
    }

    rs_trace("client finished sending request to server");
    tcp_cork_sock(to_net_fd, 0);
    /*
     * What: Uncork the request after writing its final input.
     * Why: The server may still be reading buffered data.
     */

    dcc_note_state(DCC_PHASE_COMPILE, NULL, host->hostname, DCC_REMOTE);

    /*
     * What: Read results after successful request transfer.
     * Why: A failed preprocessor leaves no remote object.
     */
    if (ret == 0 && *status == 0) {
        ret = dcc_retrieve_results(from_net_fd, status, output_fname,
                                   deps_fname, server_stderr_fname, host);
    }

    if (gettimeofday(&after, NULL)) {
        rs_log_warning("gettimeofday failed");
    } else if (host->cpp_where == DCC_CPP_ON_CLIENT) {
        double secs, rate;

        dcc_calc_rate(doti_size, &before, &after, &secs, &rate);
        rs_log(RS_LOG_INFO|RS_LOG_NONAME,
               "%lu bytes from %s compiled on %s in %.4fs, rate %.0fkB/s",
               (unsigned long) doti_size, input_fname, host->hostname,
               secs, rate);
    }

  out:
    if (local_cpu_lock_fd != -1) {
        dcc_unlock(local_cpu_lock_fd);
        local_cpu_lock_fd = -1;
    }

    /*
     * What: Close the request stream before collecting SSH.
     * Why: The daemon must see EOF before the child can exit.
     */
    if (to_net_fd != from_net_fd) {
        if (to_net_fd != -1)
            dcc_close(to_net_fd);
    }
    if (from_net_fd != -1)
        dcc_close(from_net_fd);

    /*
     * What: Reap the SSH child after closing its streams.
     * Why: A worker must not leave an unreaped transport child.
     */
    if (ssh_pid) {
        dcc_collect_child("ssh", ssh_pid, &ssh_status, timeout_null_fd);
    }

    /*
     * What: Check unsupported local directives after a failure.
     * Why: Most jobs can avoid scanning preprocessed data.
     */
    if (ret == 0 && *status != 0) {
        if ((ret = dcc_check_unsupported_directives(cpp_fname, input_fname))) {
            *unsupported = 1;
        }
    }

    return ret;
}
