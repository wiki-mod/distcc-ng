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
 * What: Serve remote compile requests.
 * Why: One path owns input, results and job cleanup.
 */



#include <config.h>

#include <stdio.h>
#include <stdlib.h>
#include <setjmp.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <sys/param.h>
#include <sys/socket.h>
#include <sys/time.h>

#include <alloca.h>

#include "distcc.h"
#include "trace.h"
#include "util.h"
#include "stats.h"
#include "rpc.h"
#include "exitcode.h"
#include "snprintf.h"
#include "dopt.h"
#include "bulk.h"
#include "exec.h"
#include "srvnet.h"
#include "hosts.h"
#include "daemon.h"
#include "stringmap.h"
#include "dotd.h"
#include "fix_debug_info.h"
#include "split_dwarf.h"
#include "compile.h"
#include "pathsafety.h"
#ifdef HAVE_GSSAPI
#include "auth.h"

/*
 * What: Retain the server GSSAPI context.
 * Why: Job authentication and teardown share its handle.
 */
extern gss_ctx_id_t distccd_ctx_handle;

/*
 * What: Record whether daemon authentication is enabled.
 * Why: The GSSAPI handshake is opt-in.
 */
int dcc_auth_enabled = 0;
#endif

/*
 * What: Keep the descriptor for the active job log.
 * Why: Remote diagnostics share the compiler stderr stream.
 */
static int dcc_compile_log_fd = -1;

/*
 * What: Declare the common job handler.
 * Why: The transport entry point calls it before its body.
 */
static int dcc_run_job(int in_fd, int out_fd);


/*
 * What: Attach the per-job diagnostic logger.
 * Why: The client gets server warnings with compiler stderr.
 */
static int dcc_add_log_to_file(const char *err_fname)
{
    if (dcc_compile_log_fd != -1) {
        rs_log_crit("compile log already open?");
        return 0;
    }

    dcc_compile_log_fd = open(err_fname, O_WRONLY|O_CREAT|O_TRUNC, 0600);
    if (dcc_compile_log_fd == -1) {
        rs_log_error("failed to open %s: %s", err_fname, strerror(errno));
        return EXIT_IO_ERROR;
    }

    rs_add_logger(rs_logger_file, RS_LOG_WARNING, NULL, dcc_compile_log_fd);

    return 0;
}



/*
 * What: Close the active job log descriptor.
 * Why: The logger must no longer reference a closed fd.
 */
static int dcc_remove_log_to_file(void)
{
    if (dcc_compile_log_fd == -1) {
        rs_log_warning("compile log not open?");
        return 0;
    }

    /*
     * What: Detach the per-job diagnostic logger.
     * Why: Logger removal must match its registration level.
     */
    rs_remove_logger(rs_logger_file, RS_LOG_WARNING, NULL,
                     dcc_compile_log_fd);

    dcc_close(dcc_compile_log_fd);

    dcc_compile_log_fd = -1;

    return 0;
}



/*
 * What: Authorize and dispatch a remote compile job.
 * Why: SSH, inetd and standalone servers share this path.
 */
int dcc_service_job(int in_fd,
                    int out_fd,
                    struct sockaddr *cli_addr,
                    int cli_len)
{
    int ret;

    dcc_job_summary_clear();

    /*
     * What: Apply the client address policy.
     * Why: SSH has no remote network address to screen.
     */
    if ((ret = dcc_check_client(cli_addr, cli_len, opt_allowed)) != 0)
        goto out;

#ifdef HAVE_GSSAPI
    if (dcc_auth_enabled) {
	    rs_log_info("Performing authentication.");

        if ((ret = dcc_gssapi_check_client(in_fd, out_fd)) != 0) {
            goto out;
        }
    } else {
	    rs_log_info("No authentication requested.");
    }

    /*
     * What: Release the authenticated GSSAPI context.
     * Why: No per-job security service uses it after the check.
     */
    if (dcc_auth_enabled) {
        dcc_gssapi_delete_ctx(&distccd_ctx_handle);
    }
#endif

    ret = dcc_run_job(in_fd, out_fd);

    dcc_job_summary();

out:
    return ret;
}


/*
 * What: Allocate a temp name for preprocessed input.
 * Why: The suffix tells the compiler its input language.
 */
static int dcc_input_tmpnam(char * orig_input,
                            char **tmpnam_ret)
{
    const char *input_exten;

    rs_trace("input file %s", orig_input);
    input_exten = dcc_find_extension(orig_input);
    if (input_exten)
        input_exten = dcc_preproc_exten(input_exten);
    if (!input_exten)
        input_exten = ".tmp";
    return dcc_make_tmpnam("distccd", input_exten, tmpnam_ret);
}



/*
 * What: Remap the requested name through DISTCC_CMDLIST.
 * Why: A configured list supplies allowed compiler names.
 */
static int dcc_remap_compiler(char **compiler_name)
{
    static int cmdlist_checked=0;
    static stringmap_t *map=0;
    const char *newname;

    /*
     * What: Load the daemon's command map once.
     * Why: Prefork workers otherwise reopen it for every job.
     */
    if (!cmdlist_checked) {
        char *filename;
        cmdlist_checked = 1;
        filename = getenv("DISTCC_CMDLIST");
        if (filename && !dcc_sane_env_path(filename)) {
            rs_log_error("ignoring malformed $DISTCC_CMDLIST value");
            filename = NULL;
        }
        if (filename) {
            const char *nw = getenv("DISTCC_CMDLIST_NUMWORDS");
            int numFinalWordsToMatch=1;
            if (nw)
                numFinalWordsToMatch = atoi(nw);
            map = stringmap_load(filename, numFinalWordsToMatch);
            if (map) {
                rs_trace("stringmap_load(%s, %d) found %d commands", filename, numFinalWordsToMatch, map->n);
            } else {
                rs_log_error("stringmap_load(%s, %d) failed: %s", filename, numFinalWordsToMatch, strerror(errno));
                return EXIT_IO_ERROR;
            }
        }
    }

    if (!map)
        return 1;

    newname = stringmap_lookup(map, *compiler_name);
    if (!newname) {
        rs_log_warning("lookup of %s in DISTCC_CMDLIST failed", *compiler_name);
        return 0;
    }

    if (strcmp(newname, *compiler_name)) {
        rs_trace("changed compiler from %s to %s", *compiler_name, newname);
        free(*compiler_name);
        *compiler_name = strdup(newname);
    }
    return 1;
}


/*
 * What: Warn if the requested compiler is a distcc symlink.
 * Why: Reentering the client on the daemon wastes a job.
 */
static int dcc_check_compiler_masq(char *compiler_name)
{
    const char *envpath, *p, *n;
    char *buf = NULL;
    struct stat sb;
    int len;
    char linkbuf[MAXPATHLEN];

    if (compiler_name[0] == '/')
        return 0;

    if (!(envpath = getenv("PATH"))) {
        rs_trace("PATH seems not to be defined");
        return 0;
    }

    for (n = p = envpath; *n; p = n) {
        n = strchr(p, ':');
        if (n)
            len = n++ - p;
        else {
            len = strlen(p);
            n = p + len;
        }
        if (asprintf(&buf, "%.*s/%s", len, p, compiler_name) == -1) {
            rs_log_crit("asprintf failed");
            return EXIT_DISTCC_FAILED;
        }

        if (lstat(buf, &sb) == -1)
            continue;
        if (!S_ISLNK(sb.st_mode)) {
            rs_trace("%s is not a symlink", buf);
            break;
        }
        if ((len = readlink(buf, linkbuf, sizeof linkbuf)) <= 0)
            continue;
        linkbuf[len] = '\0';

        if (strstr(linkbuf, "distcc")) {
            rs_log_warning("%s on distccd's path is %s and really a link to %s",
                           compiler_name, buf, linkbuf);
            break;
        } else {
            rs_trace("%s is a safe symlink to %s", buf, linkbuf);
            break;
        }
    }

    free(buf);
    return 0;
}

/*
 * What: Check the compiler against the daemon whitelist.
 * Why: Remote jobs may select only an approved compiler.
 * From: distcc/distcc#155
 */
static int dcc_check_compiler_whitelist(char *_compiler_name)
{
    char *compiler_name = _compiler_name;

    /*
     * What: Accept compiler names prefixed by /bin or /usr/bin.
     * Why: Qt Creator can send these system compiler paths.
     * From: distcc/distcc#279
     */
    const char *creator_paths[] = { "/bin/", "/usr/bin/", NULL };
    int i;
    for (i = 0 ; creator_paths[i] ; ++i) {
        size_t len = strlen(creator_paths[i]);
        /*
         * What: Compare the standard compiler prefixes by case.
         * Why: Some supported filesystems ignore pathname case.
         */
        if (strncasecmp(_compiler_name, creator_paths[i], len) == 0) {
            compiler_name = _compiler_name + len;
            break;
        }
    }

    if (strchr(compiler_name, '/')) {
        rs_log_crit("compiler name <%s> cannot be an absolute path (or must set DISTCC_CMDLIST or pass --enable-tcp-insecure)", _compiler_name);
        return EXIT_BAD_ARGUMENTS;
    }

#ifdef HAVE_FSTATAT
    int dirfd = open(LIBDIR "/distcc", O_RDONLY);

    if (dirfd < 0 || faccessat(dirfd, compiler_name, X_OK, 0) < 0) {
        char *compiler_path = NULL;
        if (asprintf(&compiler_path, "/usr/lib/distcc/%s", compiler_name) >= 0) {
            if (access(compiler_path, X_OK) < 0) {
                free(compiler_path);
                close(dirfd);
                rs_log_crit("%s not in %s or %s whitelist.", compiler_name, LIBDIR "/distcc", "/usr/lib/distcc");
                return EXIT_BAD_ARGUMENTS;
            }
            free(compiler_path);
        }
    }

    close(dirfd);

    rs_trace("%s in" LIBDIR "/distcc whitelist", compiler_name);
    return 0;
#else
    char *compiler_path;
    int ret = 0;
    if (asprintf(&compiler_path, "%s/distcc/%s", LIBDIR, compiler_name) >= 0) {
        if (access(compiler_path, X_OK) < 0) {
            free(compiler_path);
            /*
             * What: Check the system compiler whitelist as a fallback.
             * Why: Distribution packages may install under /usr/lib.
             */
            if (asprintf(&compiler_path, "/usr/lib/distcc/%s", compiler_name) >= 0) {
                if (access(compiler_path, X_OK) < 0) {
                    rs_log_crit("%s not in %s or %s whitelist.", compiler_name, LIBDIR "/distcc", "/usr/lib/distcc");
                    ret = EXIT_BAD_ARGUMENTS;
                }
                free(compiler_path);
            }
        } else {
            free(compiler_path);
	}
        rs_trace("%s in" LIBDIR "/distcc whitelist", compiler_name);
    } else {
        rs_log_crit("Couldn't check if %s is in %s whitelist.", compiler_name, LIBDIR "/distcc");
        ret = EXIT_DISTCC_FAILED;
    }
    return ret;
#endif
}

/*
 * What: List path-bearing include options.
 * Why: Joined and separate operands require distinct forms.
 */
static const char *include_options[] = {
    "-I",
    "-include",
    "--include=",
    "-imacros",
    "--imacros=",
    "-idirafter",
    "-iprefix",
    "-iwithprefix",
    "-iwithprefixbefore",
    "-isystem",
    "-iquote",
    "-isysroot",
    "--sysroot=",
    NULL
};


/*
 * What: Root an absolute input path in the job mirror.
 * Why: Relative inputs already resolve from the mirrored CWD.
 */
static int tweak_input_argument_for_server(char **argv,
                                           const char *root_dir)
{
    unsigned i;
    for (i=0; argv[i]; i++)
        if (dcc_is_source(argv[i]) && argv[i][0]=='/') {
            unsigned j = 0;
            char *prefixed_name;
            while (argv[i][j] == '/') j++;
            if (asprintf(&prefixed_name, "%s/%s",
                         root_dir,
                         argv[i] + j) == -1) {
                rs_log_crit("asprintf failed");
                return EXIT_OUT_OF_MEMORY;
            }
            rs_trace("changed input from \"%s\" to \"%s\"", argv[i],
                     prefixed_name);
            free(argv[i]);
            argv[i] = prefixed_name;
            dcc_trace_argv("command after", argv);
            return 0;
        }
    return 0;
}


static const char *prefix_map_options[] = {
    "-ffile-prefix-map=",
    "-fmacro-prefix-map=",
    "-fdebug-prefix-map=",
    "-fprofile-prefix-map=",
    NULL
};


/*
 * What: Root absolute prefix-map operands in the job mirror.
 * Why: Compilers must match mirrored paths to apply a map.
 */
static int tweak_prefix_map_arguments_for_server(char **argv,
                                                 const char *root_dir)
{
    int index_of_first_filename_char = 0;
    const char *prefix_map_option;
    unsigned int i, j;
    for (i = 0; argv[i]; ++i) {
        for (j = 0; prefix_map_options[j]; ++j) {
            if (str_startswith(prefix_map_options[j], argv[i])) {
                prefix_map_option = prefix_map_options[j];
                index_of_first_filename_char = strlen(prefix_map_option);
                if (argv[i][index_of_first_filename_char] == '/') {
                    char *buf;
                    checked_asprintf(&buf, "%s%s%s",
                                prefix_map_option,
                                root_dir,
                                argv[i] + index_of_first_filename_char);
                    if (buf == NULL) {
                        return EXIT_OUT_OF_MEMORY;
                    }
                    free(argv[i]);
                    argv[i] = buf;
                }
                break;
            }
        }
    }
    return 0;
}


/*
 * What: Root absolute include paths in the job mirror.
 * Why: The daemon receives headers under the job root.
 */
static int tweak_include_arguments_for_server(char **argv,
                                              const char *root_dir)
{
    int index_of_first_filename_char = 0;
    const char *include_option;
    unsigned int i, j;
    for (i = 0; argv[i]; ++i) {
        for (j = 0; include_options[j]; ++j) {
            if (str_startswith(include_options[j], argv[i])) {
                if (strcmp(argv[i], include_options[j]) == 0) {
                    /*
                     * What: Read the separate include option's operand.
                     * Why: Its path begins in the following argv element.
                     */
                    ++i;
                    include_option = "";
                    index_of_first_filename_char = 0;
                } else {
                    /*
                     * What: Read a joined include option's operand.
                     * Why: The compiler expects its option prefix to remain.
                     */
                    include_option = include_options[j];
                    index_of_first_filename_char = strlen(include_option);
                }
                /*
                 * What: Skip a missing include operand.
                 * Why: The compiler handles malformed commands itself.
                 */
                if (argv[i] != NULL) {
                    if (argv[i][index_of_first_filename_char] == '/') {
                        char *buf;
                        checked_asprintf(&buf, "%s%s%s",
                                 include_option,
                                 root_dir,
                                 argv[i] + index_of_first_filename_char);
                        if (buf == NULL) {
                            return EXIT_OUT_OF_MEMORY;
                        }
                        free(argv[i]);
                        argv[i] = buf;
                    }
                }
                break;
            }
        }
    }
    return 0;
}

/*
 * What: Extract the requested dependency output target.
 * Why: The compiler otherwise adds to its own target list.
 */
static int dcc_convert_mt_to_dotd_target(char **argv, char **dotd_target)
{
    int i;
    *dotd_target = NULL;

    for (i = 0; argv[i]; ++i) {
        if (strcmp(argv[i], "-MT") == 0) {
            break;
        }
    }

    if (argv[i] == NULL)
        return 0;

    if (argv[i+1] == NULL) {
        rs_trace("found -MT at the end of the command line");
        return 1;
    }

    *dotd_target = argv[i+1];

    for (; argv[i+2]; ++i) {
        argv[i] = argv[i+2];
    }

    argv[i] = argv[i+2];

    return 0;
}


/*
 * What: Prepare include paths and dependency output.
 * Why: Pump compiles in the daemon's input mirror.
 */
static int tweak_arguments_for_server(char **argv,
                                      const char *root_dir,
                                      const char *deps_fname,
                                      char **dotd_target,
                                      char ***tweaked_argv)
{
    int ret;
    *dotd_target = 0;
    if ((ret = dcc_copy_argv(argv, tweaked_argv, 3)))
      return 1;

    if ((ret = dcc_convert_mt_to_dotd_target(*tweaked_argv, dotd_target)))
      return 1;

    if (!dcc_argv_search(*tweaked_argv, "-MD") && !dcc_argv_search(*tweaked_argv, "-MMD")) {
        dcc_argv_append(*tweaked_argv, strdup("-MMD"));
    }
    dcc_argv_append(*tweaked_argv, strdup("-MF"));
    dcc_argv_append(*tweaked_argv, strdup(deps_fname));

    tweak_include_arguments_for_server(*tweaked_argv, root_dir);
    tweak_prefix_map_arguments_for_server(*tweaked_argv, root_dir);
    tweak_input_argument_for_server(*tweaked_argv, root_dir);
    return 0;
}


/*
 * What: Mirror and enter the client's working directory.
 * Why: Relative input names must resolve under the job root.
 */
static int make_temp_dir_and_chdir_for_cpp(int in_fd,
        char **temp_dir, char **client_side_cwd, char **server_side_cwd)
{

        int ret = 0;

        if ((ret = dcc_get_new_tmpdir(temp_dir)))
            return ret;
        if ((ret = dcc_r_cwd(in_fd, client_side_cwd)))
            return ret;

        /*
         * What: Reject parent components in the client CWD.
         * Why: The daemon must not leave the private input mirror.
         */
        if (dcc_cdir_has_path_traversal(*client_side_cwd)) {
            rs_log_error("rejected CDIR with a path-traversal sequence "
                         "(must not contain '..'): %s",
                         *client_side_cwd);
            return EXIT_PROTOCOL_ERROR;
        }

        checked_asprintf(server_side_cwd, "%s%s", *temp_dir, *client_side_cwd);
        if (*server_side_cwd == NULL) {
            ret = EXIT_OUT_OF_MEMORY;
        } else if ((ret = dcc_mk_tmp_ancestor_dirs(*server_side_cwd))) {
            ;
        } else if ((ret = dcc_mk_tmpdir(*server_side_cwd))) {
            ;
        } else if (chdir(*server_side_cwd) == -1) {
            ret = EXIT_IO_ERROR;
        }
        return ret;
}


/*
 * What: Read, compile and return one remote job.
 * Why: Each protocol owns a distinct result sequence.
 */
static int dcc_run_job(int in_fd,
                       int out_fd)
{
    char **argv = NULL;
    char **tweaked_argv = NULL;
    int status = 0;
    char *temp_i = NULL, *temp_o = NULL;
    char *dwo_fname = NULL;
    char *split_stage_dir = NULL, *split_client_dir = NULL;
    struct dcc_debug_options debug;
    char *err_fname = NULL, *out_fname = NULL, *deps_fname = NULL;
    char *temp_dir = NULL;
    int ret = 0, compile_ret = 0;
    char *orig_input = NULL, *orig_output = NULL;
    char *orig_input_tmp, *orig_output_tmp;
    char *dotd_target = NULL;
    pid_t cc_pid;
    enum dcc_protover protover;
    enum dcc_compress compr;
    struct timeval start, end;
    int time_ms;
    char *time_str;
    int job_result = -1;
    enum dcc_cpp_where cpp_where;
    char *server_cwd = NULL;
    char *client_cwd = NULL;
    int changed_directory = 0;

    gettimeofday(&start, NULL);

    if ((ret = dcc_make_tmpnam("distcc", ".deps", &deps_fname)))
        goto out_cleanup;
    if ((ret = dcc_make_tmpnam("distcc", ".stderr", &err_fname)))
        goto out_cleanup;
    if ((ret = dcc_make_tmpnam("distcc", ".stdout", &out_fname)))
        goto out_cleanup;

    dcc_remove_if_exists(deps_fname);
    dcc_remove_if_exists(err_fname);
    dcc_remove_if_exists(out_fname);

    dcc_add_log_to_file(err_fname);

    /*
     * What: Ignore a broken socket signal during protocol I/O.
     * Why: Return codes handle disconnects; children reset it.
     */
    dcc_ignore_sigpipe(1);

    /*
     * What: Cork the job connection before reading the request.
     * Why: Later result tokens can be buffered together.
     */
    tcp_cork_sock(out_fd, 1);

    if ((ret = dcc_r_request_header(in_fd, &protover)))
        goto out_cleanup;

    /*
     * What: Reject unsupported protocol features immediately.
     * Why: A mismatched compression format corrupts framing.
     * From: #225
     */
    if (dcc_get_features_from_protover(protover, &compr, &cpp_where)) {
        rs_log_error("client requested unsupported protocol features "
                     "(protover %d)", (int) protover);
        ret = EXIT_PROTOCOL_ERROR;
        goto out_cleanup;
    }

    /*
     * What: Log the accepted protocol and preprocessing mode.
     * Why: The daemon's log proves the actual transport.
     */
    rs_log_info("accepted job with protover %d (compr %d, cpp_where %d)",
                (int) protover, (int) compr, (int) cpp_where);

    if (cpp_where == DCC_CPP_ON_SERVER) {
        if ((ret = make_temp_dir_and_chdir_for_cpp(in_fd,
                          &temp_dir, &client_cwd, &server_cwd)))
            goto out_cleanup;
        changed_directory = 1;
    }

    if ((ret = dcc_r_argv(in_fd, "ARGC", "ARGV", &argv)))
        goto out_cleanup;

    /*
     * What: Check compiler permission before scanning argv.
     * Why: Argument scanning can invoke the selected compiler.
     * From: distcc/distcc#155
     */
    if (!dcc_remap_compiler(&argv[0]))
        goto out_cleanup;

    if ((ret = dcc_check_compiler_masq(argv[0])))
        goto out_cleanup;

    if (!opt_enable_tcp_insecure &&
        !getenv("DISTCC_CMDLIST") &&
        dcc_check_compiler_whitelist(argv[0]))
        goto out_cleanup;

    if ((ret = dcc_scan_args_debug(argv, &orig_input_tmp, &orig_output_tmp,
                                   &tweaked_argv, &debug)))
        goto out_cleanup;

    /*
     * What: Copy the original input and output names.
     * Why: Replacing argv values invalidates borrowed pointers.
     */
    orig_input = strdup(orig_input_tmp);
    orig_output = strdup(orig_output_tmp);
    if (orig_input == NULL || orig_output == NULL) {
      ret = EXIT_OUT_OF_MEMORY;
      goto out_cleanup;
    }

    dcc_free_argv(argv);
    argv = tweaked_argv;
    tweaked_argv = NULL;

    rs_trace("output file %s", orig_output);
    if (dcc_protover_is_split_dwarf_pump(protover) ||
        debug.split_mode == DCC_SPLIT_DWARF_EMBEDDED ||
        (protover == DCC_VER_4000 &&
         debug.split_mode == DCC_SPLIT_DWARF_EXTERNAL)) {
        if ((ret = dcc_stage_split_dwarf_output(orig_output,
                     debug.split_mode == DCC_SPLIT_DWARF_EMBEDDED, &temp_o,
                     &dwo_fname, &split_stage_dir, &split_client_dir)))
            goto out_cleanup;
    } else {
        if ((ret = dcc_make_tmpnam("distccd", ".o", &temp_o)))
            goto out_cleanup;
        dwo_fname = dcc_make_dwo_fname(temp_o);
        if (!dwo_fname) {
            ret = EXIT_OUT_OF_MEMORY;
            goto out_cleanup;
        }
    }

    if (cpp_where == DCC_CPP_ON_SERVER) {
        /*
         * What: Retain error codes from receiving job inputs.
         * Why: Job statistics must reflect protocol rejection.
         * From: #95, #292
         */
        /*
         * What: Receive the Pump header closure using LZO.
         * Why: The include server's codec is independent of DDWO.
         * From: #101
         */
        if ((ret = dcc_r_many_files(in_fd, temp_dir, DCC_COMPRESS_LZO1X,
                                    (mode_t) opt_job_file_mode))
            || (ret = dcc_set_output(argv, temp_o))
            || (ret = tweak_arguments_for_server(argv, temp_dir, deps_fname,
                                          &dotd_target, &tweaked_argv)))
            goto out_cleanup;
        dcc_free_argv(argv);
        argv = tweaked_argv;
        tweaked_argv = NULL;
    } else {
        if ((ret = dcc_input_tmpnam(orig_input, &temp_i)))
            goto out_cleanup;
        if ((ret = dcc_r_token_file(in_fd, "DOTI", temp_i, compr))
            || (ret = dcc_set_input(argv, temp_i))
            || (ret = dcc_set_output(argv, temp_o)))
            goto out_cleanup;
    }

    /*
     * What: Filter compiler options that load external code.
     * Why: Remote commands may not bypass the compiler policy.
     */
    char *a;
    int i;
    for (i = 0; (a = argv[i]); i++) {
        if (strncmp(a, "-fplugin=", strlen("-fplugin=")) == 0) {
            rs_log_warning("-fplugin= passed, which are insecure and not supported.");
            goto out_cleanup;
        }
        if (strncmp(a, "-specs=", strlen("-specs=")) == 0) {
            int fail = 1;
            if (arg_sysroot) {
                char *spec_file = strchr(a, '=') + 1;
                size_t spec_path_size = strlen(spec_file) + strlen(arg_sysroot) + 8;
                /*
                 * What: Allocate one specs pathname at a time.
                 * Why: Stack allocations would persist across iterations.
                 */
                char *spec_path = malloc(spec_path_size);
                if (spec_path == NULL) {
                    rs_log_error("failed to allocate %lu bytes for spec_path",
                                 (unsigned long) spec_path_size);
                    ret = EXIT_OUT_OF_MEMORY;
                    goto out_cleanup;
                }
                snprintf(spec_path, spec_path_size, "%s/%s", arg_sysroot, spec_file);
                struct stat spec_stat;
                if (stat(spec_path, &spec_stat) != -1 && (spec_stat.st_mode & S_IFMT) == S_IFREG) {
                  fail = 0;
                }
                free(spec_path);
            }
            if (fail) {
              rs_log_warning("-specs= passed, but we cannot find the specs.");
              goto out_cleanup;
            }
       }
    }

    /*
     * What: Run the selected compiler in the job sandbox.
     * Why: A permitted compiler can receive untrusted options.
     */
    if ((compile_ret = dcc_spawn_child(argv, &cc_pid,
                                       "/dev/null", out_fname, err_fname,
                                       1  ))
        || (compile_ret = dcc_collect_child("cc", cc_pid, &status, in_fd))) {
        status = W_EXITCODE(compile_ret, 0);
    }

    if ((ret = dcc_x_result_header(out_fd, protover))
        || (ret = dcc_x_cc_status(out_fd, status))
        || (ret = dcc_x_file(out_fd, err_fname, "SERR", compr, NULL))
        || (ret = dcc_x_file(out_fd, out_fname, "SOUT", compr, NULL))) {
          /*
           * What: Stop the response when the result header fails.
           * Why: A trailing object token would corrupt result framing.
           */

        if (job_result == -1)
            job_result = STATS_COMPILE_ERROR;
    } else if (WIFSIGNALED(status) || WEXITSTATUS(status)) {
        /*
         * What: Send an empty object token on compile failure.
         * Why: Zstd peers still expect two length integers.
         * From: #225
         */
        if (compr == DCC_COMPRESS_ZSTD)
            dcc_x_token_2int(out_fd, "DOTO", 0, 0);
        else
            dcc_x_token_int(out_fd, "DOTO", 0);

        if (job_result == -1)
            job_result = STATS_COMPILE_ERROR;
    } else {
        if (cpp_where == DCC_CPP_ON_SERVER) {
          rs_trace("fixing up debug info");
          /*
           * What: Rewrite the job mirror prefix in object debug data.
           * Why: The debugger must resolve client source paths.
           */
          if ((ret = dcc_fix_debug_info(temp_o, "/", temp_dir)))
            goto out_cleanup;
        }
        if (split_stage_dir) {
            struct stat dwo_stat;
            if ((ret = dcc_fix_debug_info(temp_o, split_client_dir,
                                         split_stage_dir)))
                goto out_cleanup;
            /* What: Rewrite paths inside any emitted split unit.
             * Why: A DWO repeats paths from the skeleton object.
             * From: #398, #527 */
            if (stat(dwo_fname, &dwo_stat) == 0) {
                if (dwo_stat.st_size > 0) {
                    if (temp_dir &&
                        (ret = dcc_fix_debug_info(dwo_fname, "/", temp_dir)))
                        goto out_cleanup;
                    if ((ret = dcc_fix_debug_info(dwo_fname, split_client_dir,
                                                 split_stage_dir)))
                        goto out_cleanup;
                }
            } else if (errno != ENOENT) {
                rs_log_error("failed to stat split-DWARF output: %s", strerror(errno));
                ret = EXIT_IO_ERROR;
                goto out_cleanup;
            }
        }
        if ((ret = dcc_x_file(out_fd, temp_o, "DOTO", compr, NULL)))
            goto out_cleanup;
        /*
         * What: Return DDWO before downstream dependency data.
         * Why: Only split protocols have a DDWO result slot.
         * From: #398, #527
         */
        if (protover == DCC_VER_4000
#ifdef HAVE_SPLIT_DWARF_PUMP
            || dcc_protover_is_split_dwarf_pump(protover)
#endif
            ) {
            if ((ret = dcc_x_file(out_fd, dwo_fname, "DDWO", compr, NULL)))
                goto out_cleanup;
        }

        if (cpp_where == DCC_CPP_ON_SERVER) {
            char *cleaned_dotd;
            ret = dcc_cleanup_dotd(deps_fname,
                                   &cleaned_dotd,
                                   temp_dir,
                                   dotd_target ? dotd_target : orig_output,
                                   temp_o);
            if (ret) goto out_cleanup;
            ret = dcc_x_file(out_fd, cleaned_dotd, "DOTD", compr, NULL);
            free(cleaned_dotd);
        }

        job_result = STATS_COMPILE_OK;
    }

    if (compile_ret == EXIT_IO_ERROR) {
        job_result = STATS_CLI_DISCONN;
    } else if (compile_ret == EXIT_TIMEOUT) {
        job_result = STATS_COMPILE_TIMEOUT;
    }

    dcc_critique_status(status, argv[0], orig_input, dcc_hostdef_local,
                        0);
    tcp_cork_sock(out_fd, 0);

    rs_log(RS_LOG_INFO|RS_LOG_NONAME, "job complete");

out_cleanup:

    /*
     * What: Restore the daemon working directory after a job.
     * Why: A prefork worker may serve another client.
     */
    if (changed_directory) {
      if (chdir(dcc_daemon_wd) != 0) {
        rs_log_warning("chdir(%s) failed: %s", dcc_daemon_wd, strerror(errno));
      }
    }

    switch (ret) {
    case EXIT_BUSY:
        job_result = STATS_REJ_OVERLOAD;
        break;
    case EXIT_IO_ERROR:
        job_result = STATS_CLI_DISCONN;
        break;
    case EXIT_PROTOCOL_ERROR:
        job_result = STATS_REJ_BAD_REQ;
        break;
    default:
        if (job_result != STATS_COMPILE_ERROR
            && job_result != STATS_COMPILE_OK
        && job_result != STATS_CLI_DISCONN
        && job_result != STATS_COMPILE_TIMEOUT) {
            job_result = STATS_OTHER;
        }
    }

    gettimeofday(&end, NULL);
    time_ms = (end.tv_sec - start.tv_sec) * 1000 + (end.tv_usec - start.tv_usec) / 1000;

    dcc_job_summary_append(" ");
    dcc_job_summary_append(stats_text[job_result]);

    if (job_result == STATS_COMPILE_OK) {
        dcc_stats_compile_ok(argv[0], orig_input, start, end, time_ms);
    } else {
        dcc_stats_event(job_result);
    }

    checked_asprintf(&time_str, " exit:%d sig:%d core:%d ret:%d time:%dms ",
                     WEXITSTATUS(status), WTERMSIG(status), WCOREDUMP(status),
                     ret, time_ms);
    if (time_str != NULL) dcc_job_summary_append(time_str);
    free(time_str);

    if (job_result == STATS_COMPILE_ERROR
        || job_result == STATS_COMPILE_OK) {
        dcc_job_summary_append(argv[0]);
        dcc_job_summary_append(" ");
        dcc_job_summary_append(orig_input);
    }

    dcc_remove_log_to_file();
    dcc_cleanup_tempfiles();

    free(orig_input);
    free(orig_output);

    if (argv)
        dcc_free_argv(argv);
    if (tweaked_argv)
        dcc_free_argv(tweaked_argv);

    free(temp_dir);
    free(temp_i);
    free(temp_o);

    free(deps_fname);
    free(err_fname);
    free(out_fname);
    free(dwo_fname);
    free(split_stage_dir);
    free(split_client_dir);

    free(client_cwd);
    free(server_cwd);

    return ret;
}
