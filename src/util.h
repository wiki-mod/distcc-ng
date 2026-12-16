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

#include <setjmp.h>
#include <stdio.h>
#include <time.h>
#include <stdint.h>

/*
 * What: Compares seconds before microseconds.
 * Why: Timeval ordering depends on both fields.
 */
int dcc_timecmp(struct timeval a, struct timeval b);
/*
 * What: Reads the number of runnable Linux tasks.
 * Why: The scheduler can use a direct load signal.
 */
int dcc_getcurrentload(void);
/*
 * What: Fills three load averages or missing markers.
 * Why: Some platforms return fewer than three samples.
 */
void dcc_getloadavg(double loadavg[3]);
/*
 * What: Finds a complete argument in a terminated vector.
 * Why: Substring matches would confuse distinct options.
 * From: #371, #373
 */
int argv_contains(char **argv, const char *s);
/*
 * What: Reopens a path onto the requested descriptor.
 * Why: Child I/O must use the expected descriptor number.
 */
int dcc_redirect_fd(int, const char *fname, int);
/*
 * What: Tests whether the string starts with a prefix.
 * Why: The caller supplies two non-null strings.
 * From: #371, #373
 */
int str_startswith(const char *head, const char *worm);
/*
 * What: Returns the cached hostname or UNKNOWN.
 * Why: Repeated diagnostics need no fresh lookup.
 */
char *dcc_gethostname(void);
/*
 * What: Exits after logging self and child resource use.
 * Why: Sampling failures must not block process exit.
 * From: #371, #373
 */
void dcc_exit(int exitcode) NORETURN;
/*
 * What: Reads a boolean environment setting or default.
 * Why: Invalid values must not silently enable options.
 */
int dcc_getenv_bool(const char *name, int def_value);
/*
 * What: Sets or clears close-on-exec on a descriptor.
 * Why: Other descriptor flags must survive the update.
 */
int set_cloexec_flag (int desc, int value);
/*
 * What: Sets SIGPIPE handling to ignore or default.
 * Why: Distcc handles EPIPE; external children may not.
 */
int dcc_ignore_sigpipe(int val);
/*
 * What: Unlinks an existing path and accepts ENOENT.
 * Why: Repeated cleanup must succeed if already removed.
 */
int dcc_remove_if_exists(const char *fname);
/*
 * What: Drops PATH entries through the last masquerade.
 * Why: Compiler execution must not recurse into distcc.
 */
int dcc_trim_path(const char *compiler_name);
/*
 * What: Installs a new PATH value in the environment.
 * Why: The environment retains the allocated buffer.
 */
int dcc_set_path(const char *newpath);
/*
 * What: Makes a path absolute with lexical cleanup.
 * Why: Absolute paths crossing hosts need no realpath.
 */
char *dcc_abspath(const char *path, int path_len);
/*
 * What: Returns the domain suffix of the host name.
 * Why: Qualified environment names can avoid DNS.
 */
int dcc_get_dns_domain(const char **domain_name);

#define str_equal(a, b) (!strcmp((a), (b)))


/*
 * What: Reads task states and memory from process stats.
 * Why: Unavailable fields must retain sentinel values.
 */
void dcc_get_proc_stats(int *num_D,
                        int *mem_available,
                        int *max_RSS,
                        char **max_RSS_name);
/*
 * What: Reads aggregate Linux disk sector counters.
 * Why: Partition counters would double count disk I/O.
 */
void dcc_get_disk_io_stats(int *n_reads, int *n_writes);

/*
 * What: Resolves a command through executable PATH entries.
 * Why: Skipping masquerade directories avoids recursion.
 */
int dcc_which(const char *cmd, char **out);

/*
 * What: Copies the input prefix before any separator.
 * Why: The cursor must remain at the separator.
 */
int dcc_dup_part(const char **psrc, char **pdst, const char *sep);

#ifndef HAVE_STRLCPY
/*
 * What: Copies a string with bounded NUL termination.
 * Why: This declares the fallback for missing strlcpy.
 */
size_t strlcpy(char *d, const char *s, size_t bufsize);
#endif

/*
 * What: Builds a terminated argv from whitespace tokens.
 * Why: Each token must outlive the mutable input copy.
 */
int dcc_tokenize_string(const char *in, char ***argv_ptr);

#ifndef HAVE_GETLINE
/*
 * What: Reads a line into a growable caller buffer.
 * Why: This declares the fallback for missing getline.
 */
ssize_t getline(char **lineptr, size_t *n, FILE *stream);
#endif

/*
 * What: Checks a descriptor against socket properties.
 * Why: Family zero permits any socket address family.
 */
int not_sd_is_socket(int fd, int family, int type, int listening);
