# `dcc_fix_debug_info()` leaks the padded client path and the whole object-file buffer on every call

**Fork issue:** none filed
**Fixed by:** branch [`dev/issue671_libelf-single-owner`](https://github.com/wiki-mod/distcc-ng/tree/dev/issue671_libelf-single-owner) (pull request not yet opened)
**Upstream location:** `src/fix_debug_info.c`, functions `dcc_fix_debug_info()` (lines 441-452), `mmap_file()` (line 294) and `munmap_file()` (lines 315-330)
**Checked against upstream commit:** [`8d569d19`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, checked 2026-12-02)
**Searched upstream issues/PRs for:** `fix_debug_info leak`, `client_path_plus_slashes`, `memory leak distccd` — found only [distcc/distcc#181](https://github.com/distcc/distcc/issues/181) (closed, gdb source paths), not related to the leak.

## The problem

`dcc_fix_debug_info()` runs in `distccd` after every successful
pump-mode compile (`src/serve.c`, `cpp_where == DCC_CPP_ON_SERVER`,
`dcc_fix_debug_info(temp_o, "/", temp_dir)`), with or without `-g`. A
preforked `distccd` child loops while
`ireq < child_requests || now - start < child_lifetime` (50 requests,
60 seconds, `src/prefork.c`), so it serves at least 50 requests and runs
at least 60 seconds; each leak below repeats once per such compile for
the whole lifetime of the child.

**1. Padded client path.** `dcc_fix_debug_info()` allocates
`client_path_plus_slashes` (`strlen(server_path) + 1` bytes), passes it to
`update_debug_info()` and returns without `free()`.

**2. Whole object-file buffer.** `mmap_file()` and `munmap_file()` select
their implementation with `#ifdef HAVE_SYS_MMAP_H`. `configure.ac` checks
`sys/mman.h` (line 275), which defines `HAVE_SYS_MMAN_H`;
`HAVE_SYS_MMAP_H` is never defined, and `<sys/mmap.h>` does not exist on
Linux. The `mmap()` branch is therefore never compiled. The fallback
branch reads the whole object file into `malloc(st->st_size)`, writes it
back in `munmap_file()`, and never frees it. The `read()` error path in
`mmap_file()` also returns without freeing the buffer.

## Upstream code (unchanged as of the commit above, upstream)

`src/fix_debug_info.c:441-452`:

```c
  char *client_path_plus_slashes = malloc(server_path_len + 1);
  ...
  rs_log_info("client_path_plus_slashes = %s", client_path_plus_slashes);
  return update_debug_info(path, server_path, client_path_plus_slashes);
```

`src/fix_debug_info.c:286-306` (`mmap_file()`):

```c
#ifdef HAVE_SYS_MMAP_H
  base = mmap(NULL, st->st_size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  ...
#else
  base = malloc(st->st_size);
  ...
  if (read(fd, base, st->st_size) != st->st_size) {
    ...
    close(fd);
    return NULL;
  }
#endif
```

`src/fix_debug_info.c:315-330` (`munmap_file()`): the `#else` branch
writes `base` back and closes `fd`; there is no `free(base)`.

## Fixed code (changed code as of the commit from distcc-ng fork)

Leak 1, `src/fix_debug_info.c`, `dcc_fix_debug_info()`:

```c
  rs_log_info("client_path_plus_slashes = %s", client_path_plus_slashes);
  int ret = update_debug_info_libelf(path, server_path,
                                     client_path_plus_slashes);
  free(client_path_plus_slashes);
  return ret;
```

Leak 2 does not exist in this fork: `mmap_file()`, `munmap_file()` and
`update_debug_info()` were removed when libelf became the only
implementation of the debug-path rewrite (see
`issue-398-compressed-debug-info.md`). For upstream's own code, a
possible fix (not built or tested here) is `#ifdef HAVE_SYS_MMAN_H` in
both functions, plus `free(base)` in the `read()` error path and in
`munmap_file()`'s fallback branch for platforms without `<sys/mman.h>`.

## Empirical verification

Container
`ghcr.io/wiki-mod/distcc-ng-buildtools@sha256:2fe8e8005e36207026f37067be1ec9535fa7d042e3fe145ac8f9f3ac4dd5913c`
(Debian, gcc 14.2.0), 2026-12-02. Each tree:
`./configure CFLAGS="-O1 -g -fsanitize=address -fno-omit-frame-pointer" --without-seccomp`,
`make h_fix_debug_info`. Test object: `gcc -g -c t.c` inside
`/tmp/distccd-AbC123`, then
`ASAN_OPTIONS=detect_leaks=1 h_fix_debug_info t.o / /tmp/distccd-AbC123`.

| Tree | Exit | LeakSanitizer | Server path occurrences in `t.o` (before → after) |
|---|---|---|---|
| upstream `8d569d19` | 1 | 2 leaks, 2644 bytes: 20 bytes from `dcc_fix_debug_info` (line 441), 2624 bytes from `mmap_file` (line 294) | 2 → 0 |
| fork before the fix | 1 | 1 leak, 20 bytes from `dcc_fix_debug_info` (`src/fix_debug_info.c:341`) | 2 → 0 |
| fork with the fix | 0 | no report | 2 → 0 |

Why the fork's CI did not report it: the CI ASan job runs `make check`
with `ASAN_OPTIONS=detect_leaks=0` (accepted client-side exit-time
pattern, PR #352). Same container, built with that job's exact
`./configure CFLAGS=...` line, running
`make distcc-maintainer-check TESTDISTCC_OPTS="FixDebugInfoGnuCompressed_Case FixDebugInfoNonElf_Case FixDebugInfoElf32Compressed_Case"`:

| Tree | `detect_leaks=0` | `detect_leaks=1` |
|---|---|---|
| fork before the fix | 3 × OK | 3 × FAIL, LeakSanitizer at `dcc_fix_debug_info` (`src/fix_debug_info.c:341`) |
| fork with the fix | not run | 3 × OK |
