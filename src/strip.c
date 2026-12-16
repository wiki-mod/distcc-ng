/* -*- c-file-style: "java"; indent-tabs-mode: nil; tab-width: 4; fill-column: 78 -*-
 *
 * distcc -- A simple distributed compiler system
 *
 * Copyright (C) 2002, 2003 by Martin Pool <mbp@samba.org>
 * Copyright 2008 Google Inc.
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

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>

#include <sys/stat.h>

#include "distcc.h"
#include "trace.h"
#include "util.h"
#include "exitcode.h"
#include "compile.h"

/*
 * What: Removes client-only options from remote argv.
 * Why: Preprocessed input already encodes them.
 * From: #398 #527
 */
int dcc_strip_local_args(char **from, char ***out_argv)
{
    char **to;
    int from_i, to_i;
    int from_len;

    from_len = dcc_argv_len(from);
    *out_argv = to = malloc((from_len + 1) * sizeof (char *));

    if (!to) {
        rs_log_error("failed to allocate space for arguments");
        return EXIT_OUT_OF_MEMORY;
    }

    for (from_i = to_i = 0; from[from_i]; from_i++) {
        enum dcc_operand_kind kind = dcc_driver_operand_kind(from[from_i]);

        /*
         * What: Keep forwarded options with their operands.
         * Why: An operand can resemble a local option.
         * From: #219 #398 #527
         */
        if (kind == DCC_OPERAND_FORWARD && from[from_i+1]) {
            to[to_i++] = from[from_i++];
            to[to_i++] = from[from_i];
            continue;
        }
        if (kind == DCC_OPERAND_LOCAL) {
            if (from[from_i+1])
                from_i++;
        }
        /*
         * What: Drop -x before compiling CPP output.
         * Why: GCC can ignore source lines with -x.
         * From: #398 #527
         */
        else if (str_startswith("-Wp,", from[from_i])
                 || str_startswith("-Wl,", from[from_i])
                 || str_startswith("-D", from[from_i])
                 || str_startswith("-U", from[from_i])
                 || str_startswith("-I", from[from_i])
                 || str_startswith("-l", from[from_i])
                 || str_startswith("-L", from[from_i])
                 || str_startswith("-MF", from[from_i])
                 || str_startswith("-MT", from[from_i])
                 || str_startswith("-MQ", from[from_i])
                 || str_startswith("-isystem", from[from_i])
                 || str_startswith("-iquote", from[from_i])
                 || str_startswith("-stdlib", from[from_i])
                 || str_startswith("-x", from[from_i])) {
            /*
             * What: Drop joined local option operands.
             * Why: Their values are part of the same word.
             */
            ;
        }
        else if (str_equal("-undef", from[from_i])
                 || str_equal("-nostdinc", from[from_i])
                 || str_equal("-nostdinc++", from[from_i])
                 || str_equal("-MD", from[from_i])
                 || str_equal("-MMD", from[from_i])
                 || str_equal("-MG", from[from_i])
                 || str_equal("-MP", from[from_i])) {
            /*
             * What: Drop preprocessor-only controls.
             * Why: The remote command compiles CPP output.
             */
            ;
        }
        else {
            to[to_i++] = from[from_i];
        }
    }

    to[to_i] = NULL;

    dcc_trace_argv("result", to);

    return 0;
}



/*
 * What: Removes output options for the CPP invocation.
 * Why: The preprocessor must write to its stdout pipe.
 */
int dcc_strip_dasho(char **from, char ***out_argv)
{
    char **to;
    int from_i, to_i;
    int from_len;

    from_len = dcc_argv_len(from);
    *out_argv = to = malloc((from_len + 1) * sizeof (char *));

    if (!to) {
        rs_log_error("failed to allocate space for arguments");
        return EXIT_OUT_OF_MEMORY;
    }

    for (from_i = to_i = 0; from[from_i]; ) {
        /*
         * What: Copy option pairs into the CPP command.
         * Why: An operand may spell the driver's -o.
         * From: #219 #398 #527
         */
        if (from[from_i+1] &&
            dcc_driver_operand_kind(from[from_i]) != DCC_OPERAND_NONE) {
            to[to_i++] = from[from_i++];
            to[to_i++] = from[from_i++];
            continue;
        }
        if (!strcmp(from[from_i], "-o")) {
            from_i += 2;
        }
        else if (str_startswith("-o", from[from_i])) {
            from_i++;
        }
        else {
            to[to_i++] = from[from_i++];
        }
    }

    to[to_i] = NULL;

    dcc_trace_argv("result", to);

    return 0;
}
