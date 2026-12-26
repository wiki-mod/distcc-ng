# Dependency files lose their output path or Make targets

**Fork issue:** none filed separately; found in the review of [wiki-mod/distcc-ng#706](https://github.com/wiki-mod/distcc-ng/pull/706).
**Fixed by:** `dcc_dotd_cpp_args()` and the changes to `dcc_get_dotd_info()` and `tweak_arguments_for_server()` in the fork.
**Upstream location:** `src/cpp.c:dcc_cpp_maybe`, `src/dotd.c:dcc_get_dotd_info`, `src/serve.c:dcc_convert_mt_to_dotd_target`.
**Checked against upstream commit:** [`8d569d19`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, checked 2026-12-26).
**Related upstream report:** [distcc/distcc#62](https://github.com/distcc/distcc/issues/62) (missing target directory).

## The problem

With `-MMD -o obj/x.o`, GCC and Clang write `obj/x.d` with the target
`obj/x.o`. distcc differs in these cases:

- Plain mode writes `x.d` to the current directory with the target `x.o`.
  `-MF` corrects the file name but not the target. Make then has no rule that
  rebuilds `obj/x.o` after a header change.
- Pump mode ignores the joined form `-oobj/x.o` and writes the file next to
  the source. A dot in a directory name truncates the path (`obj.d1/x` gives
  `obj.d`).
- Pump mode drops the first of several `-MT` targets.

## Upstream code (unchanged as of the commit above, upstream)

- [`dcc_cpp_maybe()`](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/src/cpp.c#L81-L95) removes `-o` and runs `-E`. The
  driver then has no object name to derive the two defaults from.
- [`dcc_get_dotd_info()`](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/src/dotd.c#L164-L284) recognises only the
  separate `-o` and `-MT`/`-MQ`, and searches the whole path for the suffix.
- [`dcc_convert_mt_to_dotd_target()`](https://github.com/distcc/distcc/blob/8d569d192141615e26a3f0b65315822e7c814c3d/src/serve.c#L539-L572) removes the
  first `-MT` from the compiler command. Its value is only used to replace
  the temporary object name, which the compiler does not print when another
  target is present.

## Fixed code (changed code as of the commit from distcc-ng fork)

The client passes the driver's own defaults to its preprocessor run:

```c
    dcc_argv_append(*cpp_argv, strdup("-MF"));
    dcc_argv_append(*cpp_argv, dotd_fname);
    if (!sets_dotd_target) {
        if (!(target = strdup(output_file)))
            return EXIT_OUT_OF_MEMORY;
        dcc_argv_append(*cpp_argv, strdup("-MQ"));
        dcc_argv_append(*cpp_argv, target);
    }
```

`dcc_get_dotd_info()` derives the name from the scanned object file and
accepts the joined forms. The server no longer removes `-MT`. Jobs with
`-Wp,-MD,FILE` or `-Wp,-MMD,FILE` stay distributed and keep their target.

## Empirical verification

Run in `ghcr.io/wiki-mod/distcc-ng-buildtools@sha256:3a7600dabe2b3e5d6c9c1b5d120fe6fa20cd02eb7aebd52613647234b377d135` with GCC 14.2.0 and Clang 19.1.7: 17 option
sets per compiler, each compared with the file the compiler writes when run
directly. `DISTCC_FALLBACK=0` was set and the daemon logged `COMPILE_OK` for
every job, except that upstream compiles `-march=native` locally.

| Client and daemon | Plain mode | Pump mode |
|---|---|---|
| Upstream `8d569d19` | 7/34 equal | 20/34 equal |
| Fork before the fix | 5/34 equal | 20/34 equal |
| Fork after the fix | 33/34 equal | 32/34 equal |

The three remaining differences existed before and are unchanged: the target
of `-Wp,-MMD,FILE` (Clang in plain mode, GCC in pump mode), and pump mode
honouring `DEPENDENCIES_OUTPUT` for Clang, which ignores it. The header list
was correct in all of them.

The fork's `DependencyOutput_Case` in `test/testdistcc.py` covers eleven option
sets in both modes. It fails before the fix and passes after it.
