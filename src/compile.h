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


struct dcc_debug_options;
struct dcc_hostdef;

/*
 * What: Distinguishes local and forwarded operands.
 * Why: Their values must not be parsed as options.
 * From: #219 #398 #527
 */
enum dcc_operand_kind {
    DCC_OPERAND_NONE,
    DCC_OPERAND_LOCAL,
    DCC_OPERAND_FORWARD
};

/*
 * What: Classifies options taking a separate operand.
 * Why: Scanning and forwarding consume the same pair.
 * From: #219 #398 #527
 */
enum dcc_operand_kind dcc_driver_operand_kind(const char *arg);

/*
 * What: Scans argv and returns effective debug options.
 * Why: The transport must ignore spelling in operands.
 * From: #398 #527
 */
int dcc_scan_args_debug(char *argv[], char **input_file, char **output_file,
                        char ***ret_newargv, struct dcc_debug_options *debug);

/*
 * What: Runs a compile on the selected remote host.
 * Why: Transport and compiler status must be kept separate.
 */
int dcc_compile_remote(char **argv,
                       const struct dcc_debug_options *debug,
                       char *input_fname,
                       char *cpp_fname,
                       char **file_names,
                       char *output_fname,
                       char *deps_fname,
                       char *server_stderr_fname,
                       pid_t cpp_pid,
                       int local_cpu_lock_fd,
                       struct dcc_hostdef *host,
                       int *status,
                       int *unsupported);


/*
 * What: Selects include scanning without a compile.
 * Why: Include-only callers need header paths, not objects.
 */
extern int dcc_scan_includes;

#ifdef HAVE_FSTATAT
/*
 * What: Checks the resolved native compiler's identity.
 * Why: Compiler paths can name family-switching wrappers.
 * From: #227 #398 #527
 */
int dcc_probe_is_clang(const char *path);
#endif

/*
 * What: Runs a timed compile and consumes its argv.
 * Why: Timing surrounds remote retries and local fallback.
 */
int dcc_build_somewhere_timed(char *argv[],
                              int sg_level,
                              int *status);

/*
 * What: Reports a newer nonexcluded dependency.
 * Why: External tests need the same freshness check.
 * From: #256 #257 #268
 */
int dcc_fresh_dependency_exists(const char *dotd_fname,
                                const char *exlude_pat,
                                time_t reference_time,
                                char **fresh_dependency);

/*
 * What: Derives the pump discrepancy counter filename.
 * Why: Compilers in the same session share the counter.
 */
int dcc_discrepancy_filename(char **filename);
