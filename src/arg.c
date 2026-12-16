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



/*
 * What: Parse and rewrite compiler arguments.
 * Why: Both sides need the same input and output.
 */

/*
 * What: TODO: Evaluate table-driven option parsing.
 * Why: Option traversal must keep operands opaque.
 */

/*
 * What: TODO: Evaluate narrower daemon parsing.
 * Why: The daemon mainly needs input and output.
 */

/*
 * What: TODO: Parse preprocessed language overrides.
 * Why: A suffix alone can misidentify language.
 */

/*
 * What: TODO: Evaluate remote assembly after CPP.
 * Why: Assembler includes can need missing files.
 */


#include <config.h>

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <string.h>
#include <fcntl.h>
#include <errno.h>
#include <assert.h>

#include <sys/stat.h>
#include <sys/wait.h>

#include "distcc.h"
#include "trace.h"
#include "util.h"
#include "exitcode.h"
#include "snprintf.h"
#include "client-config.h"
#include "hosts.h"
#include "split_dwarf.h"
#include "compile.h"


/*
 * What: Appends a token and moves the terminator.
 * Why: Callers reserve the additional token slot.
 */
int dcc_argv_append(char **argv, char *toadd)
{
    int l = dcc_argv_len(argv);
    argv[l] = toadd;
    argv[l+1] = NULL;
    return 0;
}

/*
 * What: Logs the input and output basenames.
 * Why: Long path prefixes obscure job summaries.
 */
static void dcc_note_compiled(const char *input_file, const char *output_file)
{
    const char *input_base, *output_base;

    input_base = dcc_find_basename(input_file);
    output_base = dcc_find_basename(output_file);

    rs_log(RS_LOG_INFO|RS_LOG_NONAME,
           "compile from %s to %s", input_base, output_base);
}

/*
 * What: Resolves native CPU flags on the client.
 * Why: Remote CPUs may support different features.
 * From: #227 #219 distcc/distcc#384
 */
static int dcc_resolve_march_native(char *argv[], char ***ret_newargv,
                                     int extra_args,
                                     int *ignore_range_min,
                                     int *ignore_range_max)
{
    int i, l, j, k;
    unsigned int n_words, n_slots;
    char *tok, *strtok_save;
    char **b;
    const char *compiler;
    int is_clang;
    int found_arch_native = 0, found_tune_native = 0, found_cpu_native = 0;
    int outfds[2], infds[2];
    pid_t pid;
    FILE *in;
    char buff[16384];
    char argsbuf[16384];
    char *args = NULL;

    l = dcc_argv_len(argv);
    if (l == 0 || !argv[0])
        return 0;

    /*
     * What: Preserve the caller's compiler selector.
     * Why: A wrapper path may select another frontend.
     * From: #227
     */
    compiler = argv[0];
    is_clang = 0;

    for (i = 0; i < l; i++) {
        if (!strcmp(argv[i], "-march=native"))
            found_arch_native = 1;
        else if (!strcmp(argv[i], "-mtune=native"))
            found_tune_native = 1;
        else if (!strcmp(argv[i], "-mcpu=native"))
            found_cpu_native = 1;
    }
    if (!found_arch_native && !found_tune_native && !found_cpu_native)
        return 0;

    rs_trace("-march/-mtune/-mcpu=native option found; "
             "resolving to the local machine's actual CPU flags");

    if (pipe(outfds) == -1) {
        rs_log_warning("failed to create pipe to resolve -march=native: %s",
                        strerror(errno));
        return 0;
    }
    if (pipe(infds) == -1) {
        rs_log_warning("failed to create pipe to resolve -march=native: %s",
                        strerror(errno));
        close(outfds[0]);
        close(outfds[1]);
        return 0;
    }

    pid = fork();
    if (pid == -1) {
        rs_log_warning("failed to fork to resolve -march=native: %s",
                        strerror(errno));
        close(outfds[0]); close(outfds[1]);
        close(infds[0]); close(infds[1]);
        return 0;
    }

    if (pid == 0) {
        /*
         * What: Run the probe in an isolated child.
         * Why: Failed exec must not resume the client.
         * From: #227
         */
        int devnull;

        close(outfds[1]);
        dup2(outfds[0], STDIN_FILENO);
        close(outfds[0]);
        close(infds[0]);
        dup2(infds[1], STDERR_FILENO);
        close(infds[1]);

        /*
         * What: Discard the probe's preprocessed output.
         * Why: Only the trace carries CPU flags.
         * From: #227
         */
        devnull = open("/dev/null", O_WRONLY);
        if (devnull != -1) {
            dup2(devnull, STDOUT_FILENO);
            close(devnull);
        }

        /*
         * What: Request a verbose frontend trace.
         * Why: The resolved CPU flags appear there.
         * From: #227
         */
        execlp(compiler, compiler, "-v", "-E", "-x", "c",
               found_arch_native ? "-march=native" : "-DDCC_MARCH_NATIVE_UNUSED",
               found_tune_native ? "-mtune=native" : "-DDCC_MTUNE_NATIVE_UNUSED",
               found_cpu_native  ? "-mcpu=native"  : "-DDCC_MCPU_NATIVE_UNUSED",
               "-", (char *) NULL);
        _exit(127);
    }

    /*
     * What: Close the parent's copy of the input pipe.
     * Why: The compiler probe must receive EOF.
     */
    close(outfds[0]);
    close(outfds[1]);
    close(infds[1]);

    in = fdopen(infds[0], "r");
    if (in == NULL) {
        rs_log_warning("failed to read compiler output while resolving "
                        "-march=native: %s", strerror(errno));
        close(infds[0]);
    } else {
        while (fgets(buff, sizeof(buff), in) != NULL) {
            char *cc1 = strstr(buff, "cc1");
            char *a, *end;

            if (!cc1)
                continue;
            /*
             * What: Read the frontend marker.
             * Why: Wrapper names can hide the frontend.
             * From: #227
             */
            is_clang = (cc1 != buff && cc1[-1] == '-');
            a = strstr(cc1, " - ");
            if (!a)
                continue;
            a += 3;
            end = strstr(a, " -v ");
            if (!end)
                end = strchr(a, '\n');
            if (end)
                *end = '\0';
            if (*a == '\0')
                continue;
            snprintf(argsbuf, sizeof(argsbuf), "%s", a);
            args = argsbuf;
            break;
        }
        fclose(in);
    }

    /*
     * What: Reap the probe without its exit status.
     * Why: The reader can close stderr after the trace.
     * From: #227
     */
    while (waitpid(pid, NULL, 0) == -1 && errno == EINTR)
        ;

    if (args == NULL) {
        rs_log_warning("failed to resolve -march/-mtune/-mcpu=native via "
                        "local %s; will not distribute this compilation",
                        compiler);
        return 0;
    }

    /*
     * What: Reserve room for expanded tokens.
     * Why: Clang needs a wrapper for each token.
     * From: #227
     */
    n_words = 1;
    for (i = 0; args[i]; i++)
        if (args[i] == ' ')
            n_words++;
    n_slots = is_clang ? n_words * 2 : n_words;

    b = malloc((size_t)(l + extra_args + (int)n_slots) * sizeof(argv[0]));
    if (b == NULL) {
        rs_log_warning("failed to allocate argv while resolving "
                        "-march=native");
        return 0;
    }

    j = 0;
    *ignore_range_min = *ignore_range_max = 0;
    for (i = 0; i < l; i++) {
        if (!strcmp(argv[i], "-march=native") ||
            !strcmp(argv[i], "-mtune=native") ||
            !strcmp(argv[i], "-mcpu=native")) {
            if (*ignore_range_max == *ignore_range_min) {
                /*
                 * What: Replace the first native flag only.
                 * Why: All occurrences use the same CPU.
                 * From: #227
                 */
                int clang_force_next = 0;

                *ignore_range_min = j;
                for (tok = strtok_r(args, " ", &strtok_save); tok;
                     tok = strtok_r(NULL, " ", &strtok_save)) {
                    if (is_clang) {
                        if (!strncmp(tok, "-target", strlen("-target"))) {
                            clang_force_next = 1;
                        } else if (!clang_force_next) {
                            /*
                             * What: Skip non-target flags.
                             * Why: Target pairs set CPUs.
                             * From: distcc/distcc#384
                             */
                            continue;
                        } else {
                            clang_force_next = 0;
                        }
                        if ((b[j++] = strdup("-Xclang")) == NULL)
                            goto alloc_fail;
                    } else if (tok[0] != '-' || tok[1] != 'm') {
                        /*
                         * What: Keep GCC machine options.
                         * Why: Verbose output mixes flags.
                         * From: #227
                         */
                        continue;
                    }
                    if ((b[j++] = strdup(tok)) == NULL)
                        goto alloc_fail;
                }
                *ignore_range_max = j;
            }
            continue;
        }
        if ((b[j++] = strdup(argv[i])) == NULL)
            goto alloc_fail;
    }

    if (*ignore_range_max == *ignore_range_min) {
        /*
         * What: Reject an empty CPU expansion.
         * Why: An unresolved native job cannot move.
         * From: #227
         */
        rs_log_warning("could not extract resolved CPU flags from %s "
                        "output; will not distribute this compilation",
                        compiler);
        for (k = 0; k < j; k++)
            free(b[k]);
        free(b);
        return 0;
    }

    b[j] = NULL;
    *ret_newargv = b;
    return 1;

alloc_fail:
    rs_log_warning("failed to duplicate argument while resolving "
                    "-march=native");
    for (k = 0; k < j; k++)
        free(b[k]);
    free(b);
    return 0;
}

/*
 * What: Classifies known options with a separate operand.
 * Why: Operand arity and forwarding are independent.
 * From: #219 #398 #527
 */
enum dcc_operand_kind dcc_driver_operand_kind(const char *arg)
{
    static const char *const local[] = {
        "-D", "-I", "-U", "-L", "-l", "-MF", "-MT", "-MQ",
        "-include", "-imacros", "-iprefix", "-iwithprefix", "-isystem",
        "-iwithprefixbefore", "-idirafter", "-iquote", "-Xpreprocessor",
        "-x", NULL
    };
    static const char *const forwarded[] = {
        "-B", "--prefix", "-F", "-u", "-Xlinker", "-Xclang",
        "-isysroot", "--sysroot", "-resource-dir", NULL
    };
    int i;

    for (i = 0; local[i] != NULL; i++)
        if (!strcmp(arg, local[i]))
            return DCC_OPERAND_LOCAL;
    for (i = 0; forwarded[i] != NULL; i++)
        if (!strcmp(arg, forwarded[i]))
            return DCC_OPERAND_FORWARD;
    return DCC_OPERAND_NONE;
}


/*
 * What: Applies a split-DWARF driver mode option.
 * Why: The last actual mode flag is authoritative.
 * From: #398 #527
 */
static int dcc_split_option_mode(const char *arg,
                                 enum dcc_split_dwarf_mode *mode)
{
    if (!strcmp(arg, "-gsplit-dwarf") ||
        !strcmp(arg, "-gsplit-dwarf=split"))
        *mode = DCC_SPLIT_DWARF_EXTERNAL;
    else if (!strcmp(arg, "-gsplit-dwarf=single"))
        *mode = DCC_SPLIT_DWARF_EMBEDDED;
    else if (!strcmp(arg, "-gno-split-dwarf"))
        *mode = DCC_SPLIT_DWARF_NONE;
    else
        return 0;
    return 1;
}


/*
 * What: Parses one compile and prepares a copied argv.
 * Why: Debug options must not be inferred from operands.
 * From: #398 #527
 */
int dcc_scan_args_debug(char *argv[], char **input_file, char **output_file,
                        char ***ret_newargv, struct dcc_debug_options *debug)
{
    int seen_opt_c = 0, seen_opt_s = 0, custom_split_output = 0;
    struct dcc_debug_options options = { DCC_SPLIT_DWARF_NONE, 0, 0 };
    int i;
    char *a;
    int ret;
    int ignore_range_min = 0, ignore_range_max = 0;

    /*
     * What: Resolve native CPU flags first.
     * Why: Successful expansion provides owned argv.
     * From: #227
     */
    if (!dcc_resolve_march_native(argv, ret_newargv, 4,
                                   &ignore_range_min, &ignore_range_max)) {
        if ((ret = dcc_copy_argv(argv, ret_newargv, 4)) != 0)
            return ret;
    }
    argv = *ret_newargv;

    /*
     * What: TODO: Audit copied argv ownership.
     * Why: The scanner allocates a new owning vector.
     */

    dcc_trace_argv("scanning arguments", argv);

    /*
     * What: Reject unexpected driver-level options.
     * Why: Implicit compiler insertion runs first.
     */
    if (argv[0][0] == '-') {
        rs_log_error("unrecognized distcc option: %s", argv[0]);
        exit(EXIT_BAD_ARGUMENTS);
    }

    *input_file = *output_file = NULL;

    for (i = 0; (a = argv[i]); i++) {
        /*
         * What: Skip the CPU expansion range.
         * Why: Frontend flags are not driver options.
         * From: #227 #219
         */
        if (i >= ignore_range_min && i < ignore_range_max)
            continue;
        if (a[0] == '-') {
            if (!strncmp(a, "-g", 2))
                options.has_debug_flags = 1;
            if (dcc_split_option_mode(a, &options.split_mode))
                continue;
            if (str_startswith("-fdebug-compilation-dir=", a) ||
                str_startswith("-ffile-compilation-dir=", a))
                options.has_compilation_dir = 1;
            else if (!strcmp(a, "-fdebug-compilation-dir")) {
                options.has_compilation_dir = 1;
                if (argv[i+1])
                    i++;
                continue;
            }

            if (!strcmp(a, "-E")) {
                rs_trace("-E call for cpp must be local");
                return EXIT_LOCAL_CPP;
            } else if (!strcmp(a, "-MD") || !strcmp(a, "-MMD")) {
                /*
                 * What: Allow dependency side output.
                 * Why: These flags still run the compiler.
                 */
            } else if (!strcmp(a, "-MG") || !strcmp(a, "-MP")) {
                /*
                 * What: Allow dependency modifiers.
                 * Why: They do not start CPP by themselves.
                 */
            } else if (!strcmp(a, "-x") && argv[i+1] &&
                       !str_startswith("c", argv[i+1]) &&
                       !str_startswith("objective-c", argv[i+1]) &&
                       !str_startswith("go", argv[i+1])) {
                rs_log_info("unsupported -x language; must be local");
                return EXIT_DISTCC_FAILED;
            } else if (dcc_driver_operand_kind(a) != DCC_OPERAND_NONE) {
                if (argv[i+1])
                    i++;
            } else if (!strncmp(a, "-MF", 3) || !strncmp(a, "-MT", 3) ||
                       !strncmp(a, "-MQ", 3)) {
            } else if (a[1] == 'M') {
                /*
                 * What: Route preprocessing locally.
                 * Why: CPP cannot return an object.
                 */
                rs_trace("%s implies -E (maybe) and must be local", a);
                return EXIT_DISTCC_FAILED;
            } else if (!strcmp(a, "-march=native")) {
                rs_trace("-march=native generates code for local machine; "
                         "must be local");
                return EXIT_DISTCC_FAILED;
            } else if (!strcmp(a, "-mtune=native")) {
                rs_trace("-mtune=native optimizes for local machine; "
                         "must be local");
                return EXIT_DISTCC_FAILED;
            } else if (!strcmp(a, "-mcpu=native")) {
                rs_trace("-mcpu=native optimizes for local machine; "
                         "must be local");
                return EXIT_DISTCC_FAILED;
            } else if (!strcmp(a, "-flto") || str_startswith("-flto=", a)) {
                /*
                 * What: Honor the LTO routing setting.
                 * Why: Remote LTO is supported by default.
                 * From: #207 distcc/distcc#413
                 */
                if (dcc_getenv_bool("DISTCC_LOCAL_LTO",
                                     dcc_client_config_get()->local_lto)) {
                    rs_trace("LTO compilation forced local by "
                             "configuration; must be local");
                    return EXIT_DISTCC_FAILED;
                }
            } else if (str_startswith("-Wa,", a)) {
                /*
                 * What: Keep assembler listings local.
                 * Why: No wire field carries the listings.
                 */
                if (strstr(a, ",-a") || strstr(a, "--MD")) {
                    rs_trace("%s must be local", a);
                    return EXIT_DISTCC_FAILED;
                }
            } else if (!strcmp(a, "-S")) {
                seen_opt_s = 1;
            } else if (!strcmp(a, "-fprofile-arcs")
                       || !strcmp(a, "-ftest-coverage")
		       || !strcmp(a, "--coverage")
		       || !strncmp(a, "-fprofile-generate", 18)
		       || !strncmp(a, "-fprofile-use", 13)
		       || !strncmp(a, "-fauto-profile", 14)
		       || !strcmp(a, "-fprofile-correction")) {
                rs_log_info("compiler will emit/use profile info; must be local");
                return EXIT_DISTCC_FAILED;
            } else if (!strcmp(a, "-dumpbase") ||
                       !strcmp(a, "-dumpbase-ext")) {
                enum dcc_split_dwarf_mode potential;

                /*
                 * What: Keep ambiguous mode pairs local.
                 * Why: Drivers disagree on the next word.
                 * From: #398 #527
                 */
                if (argv[i+1] &&
                    dcc_split_option_mode(argv[i+1], &potential)) {
                    rs_log_info("ambiguous split-DWARF operand; must be local");
                    return EXIT_DISTCC_FAILED;
                }
                if (!strcmp(a, "-dumpbase"))
                    custom_split_output = 1;
                if (argv[i+1])
                    i++;
            } else if (!strcmp(a, "-dumpdir")) {
                custom_split_output = 1;
                if (argv[i+1])
                    i++;
            } else if (!strcmp(a, "-frepo")) {
                rs_log_info("compiler will emit .rpo files; must be local");
                return EXIT_DISTCC_FAILED;
            } else if (str_startswith("-x", a)
                       && argv[i+1]
                       && !str_startswith("c", argv[i+1])
                       && !str_startswith("c++", argv[i+1])
                       && !str_startswith("objective-c", argv[i+1])
                       && !str_startswith("objective-c++", argv[i+1])
                       && !str_startswith("go", argv[i+1])
                       ) {
                rs_log_info("gcc's -x handling is complex; running locally for %s", argv[i+1] ? argv[i+1] : "empty");
                return EXIT_DISTCC_FAILED;
            } else if (str_startswith("-dr", a)) {
                rs_log_info("gcc's debug option %s may write extra files; "
                            "running locally", a);
                return EXIT_DISTCC_FAILED;
            } else if (!strcmp(a, "-c")) {
                seen_opt_c = 1;
            } else if (!strcmp(a, "-o")) {
                a = argv[++i];
                goto GOT_OUTPUT;
            } else if (str_startswith("-o", a)) {
                a += 2;
                goto GOT_OUTPUT;
            }
        } else {
            if (dcc_is_source(a)) {
                rs_trace("found input file \"%s\"", a);
                if (*input_file) {
                    rs_log_info("do we have two inputs?  i give up");
                    return EXIT_DISTCC_FAILED;
                }
                *input_file = a;
            } else if (str_endswith(".o", a)) {
              GOT_OUTPUT:
                rs_trace("found object/output file \"%s\"", a);
                if (*output_file) {
                    rs_log_info("called for link?  i give up");
                    return EXIT_DISTCC_FAILED;
                }
                *output_file = a;
            }
        }
    }

    /*
     * What: Keep compiler-named split outputs local.
     * Why: DDWO has no field for per-file output paths.
     * From: #398 #527
     */
    if (custom_split_output && options.split_mode != DCC_SPLIT_DWARF_NONE) {
        rs_log_info("custom split-DWARF output; must be local");
        return EXIT_DISTCC_FAILED;
    }

    /*
     * What: TODO: Evaluate input existence checks.
     * Why: The daemon cannot see the client files.
     */

    if (!seen_opt_c && !seen_opt_s) {
        rs_log_info("compiler apparently called not for compile");
        return EXIT_DISTCC_FAILED;
    }

    if (!*input_file) {
        rs_log_info("no visible input file");
        return EXIT_DISTCC_FAILED;
    }

    if (dcc_source_needs_local(*input_file))
        return EXIT_DISTCC_FAILED;

    if (!*output_file) {
        /*
         * What: Derive an omitted output filename.
         * Why: Only compile jobs reach this default.
         */
        char *ofile;

        /*
         * What: Prefer -S for combined -S and -c.
         * Why: The compiler stops before assembling.
         */
        if (seen_opt_s) {
            if (dcc_output_from_source(*input_file, ".s", &ofile))
                return EXIT_DISTCC_FAILED;
        } else if (seen_opt_c) {
            if (dcc_output_from_source(*input_file, ".o", &ofile))
                return EXIT_DISTCC_FAILED;
        } else {
            rs_log_crit("this can't be happening(%d)!", __LINE__);
            return EXIT_DISTCC_FAILED;
        }
        rs_log_info("no visible output file, going to add \"-o %s\" at end",
                      ofile);
        dcc_argv_append(argv, strdup("-o"));
        dcc_argv_append(argv, ofile);
        *output_file = ofile;
    }

    dcc_note_compiled(*input_file, *output_file);

    if (strcmp(*output_file, "-") == 0) {
        /*
         * What: Keep ambiguous stdout output local.
         * Why: Compilers disagree whether '-' is a path.
         */
        rs_log_info("output to stdout?  running locally");
        return EXIT_DISTCC_FAILED;
    }

    if (debug)
        *debug = options;
    return 0;
}


/*
 * What: Scans compile argv without debug metadata.
 * Why: Existing argument-only callers share the parser.
 * From: #398 #527
 */
int dcc_scan_args(char *argv[], char **input_file, char **output_file,
                  char ***ret_newargv)
{
    return dcc_scan_args_debug(argv, input_file, output_file, ret_newargv,
                               NULL);
}


/*
 * What: Replaces compile actions with the new one.
 * Why: The preprocessor must not also compile.
 */
int dcc_set_action_opt(char **a, const char *new_c)
{
    int gotone = 0;

    for (; *a; a++) {
        if (a[1] && dcc_driver_operand_kind(*a) != DCC_OPERAND_NONE) {
            a++;
            continue;
        }
        if (!strcmp(*a, "-c") || !strcmp(*a, "-S")) {
            *a = strdup(new_c);
            if (*a == NULL) {
                rs_log_error("strdup failed");
                exit(EXIT_OUT_OF_MEMORY);
            }
            gotone = 1;
            /*
             * What: Replace every compile-stage option.
             * Why: A later -c or -S can change the action.
             */
        }
    }

    if (!gotone) {
        rs_log_error("failed to find -c or -S");
        return EXIT_DISTCC_FAILED;
    } else {
        return 0;
    }
}



/*
 * What: Replaces and frees the previous output path.
 * Why: Its forms must match the argument scanner.
 * From: #398 #527
 */
int dcc_set_output(char **a, char *ofname)
{
    int i;

    for (i = 0; a[i]; i++) {
        if (a[i+1] && dcc_driver_operand_kind(a[i]) != DCC_OPERAND_NONE) {
            i++;
            continue;
        }
        if (0 == strcmp(a[i], "-o") && a[i+1] != NULL) {
            rs_trace("changed output from \"%s\" to \"%s\"", a[i+1], ofname);
            char *newptr = strdup(ofname);
            if (newptr == NULL) {
                rs_log_crit("failed to allocate space for output parameter");
                return EXIT_OUT_OF_MEMORY;
            }
            free(a[i+1]);
            a[i+1] = newptr;
            dcc_trace_argv("command after", a);
            return 0;
        } else if (0 == strncmp(a[i], "-o", 2)) {
            char *newptr;
            rs_trace("changed output from \"%s\" to \"%s\"", a[i]+2, ofname);
            if (asprintf(&newptr, "-o%s", ofname) == -1) {
                rs_log_crit("failed to allocate space for output parameter");
                return EXIT_OUT_OF_MEMORY;
            }
            free(a[i]);
            a[i] = newptr;
            dcc_trace_argv("command after", a);
            return 0;
        }
    }

    rs_log_error("failed to find \"-o\"");
    return EXIT_DISTCC_FAILED;
}

/*
 * What: TODO: Unify input detection and replacement.
 * Why: The two scans must identify the same argument.
 */

/*
 * What: Replaces the source path and frees its value.
 * Why: Remote jobs compile the staged input.
 */
int dcc_set_input(char **a, char *ifname)
{
    int i;

    for (i = 1; a[i]; i++) {
        if (a[i+1] && (!strcmp(a[i], "-o") ||
            dcc_driver_operand_kind(a[i]) != DCC_OPERAND_NONE)) {
            i++;
            continue;
        }
        if (dcc_is_source(a[i])) {
            rs_trace("changed input from \"%s\" to \"%s\"", a[i], ifname);
            free(a[i]);
            a[i] = strdup(ifname);
            if (a[i] == NULL) {
                rs_log_crit("failed to allocate space for input parameter");
                return EXIT_OUT_OF_MEMORY;
            }
            dcc_trace_argv("command after", a);
            return 0;
        }
    }

    rs_log_error("failed to find input file");
    return EXIT_DISTCC_FAILED;
}

/*
 * What: Counts words in a -Wp option expansion.
 * Why: The replacement argv is allocated first.
 */
static int count_extra_args(char *dash_Wp_option) {
    int extra_args = 0;
    char *comma = dash_Wp_option + strlen("-Wp");
    while (comma != NULL) {
        char *opt = comma + 1;
        comma = strchr(opt, ',');
        if (str_startswith("-MD,", opt) ||
            str_startswith("-MMD,", opt))
        {
            char *filename = comma + 1;
            comma = strchr(filename, ',');
            extra_args += 3;
        } else {
            extra_args++;
        }
    }
    return extra_args;
}

/*
 * What: Expands one -Wp list into allocated entries.
 * Why: Later passes need named dependency options.
 */
static int copy_extra_args(char **dest_argv, char *dash_Wp_option,
                           int extra_args) {
    int i = 0;
    char *comma = dash_Wp_option + strlen("-Wp");
    while (comma != NULL) {
        char *opt = comma + 1;
        comma = strchr(opt, ',');
        if (comma) *comma = '\0';
        dest_argv[i] = strdup(opt);
        if (!dest_argv[i]) return EXIT_OUT_OF_MEMORY;
        i++;
        if (strcmp(opt, "-MD") == 0 || strcmp(opt, "-MMD") == 0) {
            char *filename;
            if (!comma) {
                rs_log_warning("'-Wp,-MD' or '-Wp,-MMD' option is missing "
                               "filename argument");
                break;
            }
            filename = comma + 1;
            comma = strchr(filename, ',');
            if (comma) *comma = '\0';
            dest_argv[i] = strdup("-MF");
            if (!dest_argv[i]) return EXIT_OUT_OF_MEMORY;
            i++;
            dest_argv[i] = strdup(filename);
            if (!dest_argv[i]) return EXIT_OUT_OF_MEMORY;
            i++;
        }
    }
    assert(i == extra_args);
    return 0;
}


/*
 * What: Expands comma-separated CPP arguments.
 * Why: Later passes need only the ordinary argv form.
 */
int dcc_expand_preprocessor_options(char ***argv_ptr) {
    int i, j, ret;
    char **argv = *argv_ptr;
    char **new_argv;
    int argc = dcc_argv_len(argv);
    for (i = 0; argv[i]; i++) {
        if (str_startswith("-Wp,", argv[i])) {
            int extra_args = count_extra_args(argv[i]);
            assert(extra_args >= 1);

            new_argv = calloc(argc + extra_args, sizeof(char *));
            if (!new_argv) {
                return EXIT_OUT_OF_MEMORY;
            }
            for (j = 0; j < i; j++) {
                new_argv[j] = argv[j];
            }
            if ((ret = copy_extra_args(new_argv + i, argv[i],
                                       extra_args)) != 0) {
                free(new_argv);
                return ret;
            }
            for (j = i + 1; j <= argc; j++) {
                new_argv[j + extra_args - 1] = argv[j];
            }
            free(argv);
            *argv_ptr = argv = new_argv;
            i += extra_args - 1;
            argc += extra_args - 1;
        }
    }
    return 0;
}
