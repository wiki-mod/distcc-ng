# `dcc_fix_debug_info()` silently fails to rewrite compressed ELF debug sections

**Fork issue:** [wiki-mod/distcc-ng#398](https://github.com/wiki-mod/distcc-ng/issues/398), [wiki-mod/distcc-ng#671](https://github.com/wiki-mod/distcc-ng/issues/671) (unchecked offsets in the raw reader)
**Fixed by:** [wiki-mod/distcc-ng#487](https://github.com/wiki-mod/distcc-ng/pull/487) (`SHF_COMPRESSED`) and [wiki-mod/distcc-ng#526](https://github.com/wiki-mod/distcc-ng/pull/526) (legacy GNU `.zdebug_*`); raw reader removed on branch [`dev/issue671_libelf-single-owner`](https://github.com/wiki-mod/distcc-ng/tree/dev/issue671_libelf-single-owner) (pull request not yet opened)
**Upstream location:** `src/fix_debug_info.c`, functions `FindElfSection`/`update_section`/`replace_string`/`update_debug_info`/`dcc_fix_debug_info`
**Checked against upstream commit:** [`1ff5357c`](https://github.com/distcc/distcc/commit/1ff5357cb2dd570501d07114aceb90260059ad3f) (`master`, checked 2026-08-14) for the `SHF_COMPRESSED` case; re-confirmed still unfixed on `master` [`8d569d1`](https://github.com/distcc/distcc/commit/8d569d1) (checked 2026-09-07) for the GNU `.zdebug_*` case -- upstream's `update_debug_info()` walks only `.debug_info`/`.debug_str`/`.debug_line_str` (no `.zdebug_*` names) and has no `SHF_COMPRESSED`, `elf_compress`, or `elf_compress_gnu` handling anywhere. Re-confirmed on `master` [`8d569d19`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (checked 2026-12-02) for the unchecked offsets in `FindElfSection()`: upstream's function is identical to this fork's pre-#671 copy apart from one comment.
**Searched upstream issues/PRs for:** `SHF_COMPRESSED compressed debug`, `fix_debug_info compressed`, `compressed debug section`, `gz=zlib gdb`, `elf_compress`, `compress-debug-sections`, `zdebug` -- no matching report or fix attempt found, open or closed. For the unchecked offsets: `FindElfSection`, `fix_debug_info` -- only distcc/distcc#8 and distcc/distcc#12 (old build failures), nothing about bounds checks.

## The problem

In pump mode, `dcc_fix_debug_info()` rewrites the server-side compilation
directory baked into a compiled object's DWARF debug info back to the
client-side path, via a raw byte search-and-replace directly on the
mmap'd `.debug_info`/`.debug_str`/`.debug_line_str` section contents
(`update_section`/`replace_string`). This assumes the search string is
still present byte-for-byte in the section's raw bytes -- true only when
the section is uncompressed.

When the assembler compresses a debug section (`SHF_COMPRESSED`, e.g. via
`as --compress-debug-sections=zlib`, dispatched by `gcc -gz=zlib` or by
some distros'/toolchains' own default flags), the search string only
exists in *decompressed* form; the raw compressed bytes never contain it.
`replace_string()`'s `memcmp` scan finds zero occurrences, and the
function returns success anyway -- the rewrite silently never happens.
The binary keeps its server-side compilation directory baked in; `gdb`
(client-side) then cannot locate the source file.

This is not specific to any one distro's toolchain: it is
size-dependent (the assembler only compresses a section once its content
crosses a size threshold), so it can pass on a short build path and fail
on a longer, more realistic one -- e.g. a CI runner's deeper workspace
path, or (in `distccd`'s own case) its server-side temp-directory path
concatenated with the client's own working directory.

### GNU `.zdebug_*` variant (fork PR #526)

There is a second, older compression form: GNU-style, produced by
`-Wa,--compress-debug-sections=zlib-gnu`. It carries **no**
`SHF_COMPRESSED` flag; instead the section is renamed with a `z` prefix
(`.debug_info` -> `.zdebug_info`) and holds a `ZLIB` magic + size header.
Upstream is doubly blind to it: `update_debug_info()` never lists any
`.zdebug_*` name, and even if it did, the raw scan would still see
compressed bytes. The same silent no-rewrite results.

### Unchecked ELF header and section offsets (fork issue #671)

`FindElfSection()` parses the ELF header and section table by hand and
trusts every offset and size it reads from the file:

1. `e_ident[EI_CLASS]` and `e_ident[EI_DATA]` are read after only
   `SELFMAG` (4) bytes are known to exist.
2. `e_shoff` and `e_shstrndx` are read before the
   `elf_size < sizeof(*elf_header)` check, in both the ELF32 and the ELF64
   branch.
3. `e_shstrndx` is not checked against the section count.
4. The section count (`e_shnum`, or `sections[0].sh_size`) is not checked
   against the file size.
5. `string_section->sh_offset + sh_name` is not checked, and `strcmp()`
   reads the name without a bound.
6. `sh_offset` and `sh_size` of the matched section are not checked
   against the file size; `update_section()` then passes that range to
   `replace_string()`, which **writes** into it with `memcpy()`.
7. The 64-bit `sh_size` is stored in an `int`.

The input is the object file the server's own compiler just wrote, so a
malformed file does not occur with a working compiler; a truncated or
corrupted object makes `distccd` read, and in case 6 write, outside the
mapped file.

## Upstream code (unchanged as of the commit above, upstream)

```c
static int replace_string(void *base, size_t size,
                           const char *search, const char *replace) {
  char *start = (char *) base;
  char *end = (char *) base + size;
  int count = 0;
  char *p;
  size_t search_len = strlen(search);
  size_t replace_len = strlen(replace);

  assert(replace_len == search_len);

  if (size < search_len + 1)
    return 0;
  for (p = start; p < end - search_len - 1; p++) {
    if (memcmp(p, search, search_len) == 0) {
      memcpy(p, replace, replace_len);
      count++;
    }
  }
  return count;
}
```

No check anywhere in `update_section()`/`FindElfSection()` for the
section's `sh_flags & SHF_COMPRESSED` bit before running this scan.

`src/fix_debug_info.c:177-188` (`FindElfSection()`, ELF64 branch; the
ELF32 branch at `:129-140` has the same order):

```c
  } else if (elf32_header->e_ident[EI_CLASS] == ELFCLASS64) {
    /* The double cast below avoids warnings with -Wcast-align. */
    const Elf64_Ehdr *elf_header = (const Elf64_Ehdr *) (const void *) elf_base;
    const Elf64_Shdr *sections =
        (const Elf64_Shdr *) (const void *) (elf_base + elf_header->e_shoff);
    const Elf64_Shdr *string_section = sections + elf_header->e_shstrndx;
    const Elf64_Shdr *desired_section = NULL;

    if (elf_size < (off_t) sizeof(*elf_header)) {
      rs_trace("object file is too small for ELF header; maybe got truncated?");
      return 0;
    }
```

## Fixed code (changed code as of the commit from distcc-ng fork)

Adds an optional `libelf` (elfutils) code path, preferred over the raw
`<elf.h>` one when available, that decompresses the section before the
same `replace_string()` scan runs unchanged, then recompresses it and
writes the file back via `elf_update()`, which recomputes the ELF layout
itself (a same-length decompressed edit can still change the
*compressed* size):

```c
was_compressed = (shdr.sh_flags & SHF_COMPRESSED) != 0;
if (was_compressed && elf_compress(scn, 0, 0) < 0) {
  /* trace + return 0, leaving this section unrewritten */
}

data = elf_getdata(scn, NULL);
count = replace_string(data->d_buf, data->d_size, search, replace);
if (count > 0) {
  elf_flagdata(data, ELF_C_SET, ELF_F_DIRTY);
}

if (was_compressed) {
  int rc = elf_compress(scn, ELFCOMPRESS_ZLIB, 0);
  if (rc == 0) {
    rc = elf_compress(scn, ELFCOMPRESS_ZLIB, ELF_CHF_FORCE);
  }
  /* rc < 0: abort without calling elf_update(), leaving the file
   * untouched rather than half-edited */
}
```

PR #526 extends this: a `.zdebug_*` section (detected by name prefix,
since it has no `SHF_COMPRESSED` flag) is (de)compressed with
`elf_compress_gnu()` instead of `elf_compress()`, with the same
`ELF_CHF_FORCE` retry and the same abort-the-write-on-failed-recompress
contract; the `.zdebug_*` name is preserved so no rename is needed. The
three `.zdebug_*` names are added to the section list `update_debug_info_libelf()` walks. This also makes the pre-existing
`AC_CHECK_FUNCS([elf_compress_gnu])` probe load-bearing (it was checked
but never called).

`configure.ac` gains a `--with-libelf` probe (`PKG_CHECK_MODULES` plus a
real `AC_CHECK_FUNCS([elf_compress elf_compress_gnu])` probe, not an
assumed minimum elfutils version).

Issue #671 makes libelf the only implementation: `FindElfSection()`,
`update_section()`, `mmap_file()`, `munmap_file()` and
`update_debug_info()` are removed, and `configure` fails on any platform
that has `<elf.h>` but no libelf providing `elf_compress`
(`--without-libelf` is rejected there). libelf validates the header,
section table, string table and section ranges itself, so the unchecked
offsets above no longer exist in this fork. Platforms without `<elf.h>`
keep the existing no-op.

## Empirical verification

Built and ran the project's own `h_fix_debug_info` `TEST`-mode harness
against a real `gcc -gz=zlib -g -c` object with a long, realistic
compilation-directory path (reliably crosses the compression threshold on
`.debug_line_str`, confirmed via `readelf -SW`'s `C` flag) inside
`ghcr.io/wiki-mod/distcc-ng-buildtools` on a real host: the unfixed code
traces "has no occurrences" and leaves `DW_AT_comp_dir` unchanged; the
`libelf`-fixed code correctly rewrites it, the section stays compressed,
and the resulting object still links and runs correctly. Also verified
end-to-end through the real `distcc`/`distccd` pump-mode pipeline via a
new `GdbCompressedDebugInfo_Case` test (`test/testdistcc.py`, forces
`-gz=zlib` on `Gdb_Case`'s existing compile-link-gdb-verify flow): passes
with the fix.

For the GNU `.zdebug_*` variant (PR #526): built `h_fix_debug_info` from
the unfixed and fixed trees against a fixture whose `DW_AT_comp_dir` lands
in `.zdebug_info` (`-gdwarf-4 -gstrict-dwarf -fno-merge-debug-strings
-Wa,--compress-debug-sections=zlib-gnu`), inside
`ghcr.io/wiki-mod/distcc-ng-buildtools` on a real host: the unfixed code
traces `has no ".debug_info" section` and leaves the path unrewritten; the
fixed code rewrites it, the section stays `.zdebug_info`, and the object
relinks and runs. Covered end-to-end by a new `FixDebugInfoGnuCompressed_Case` (`test/testdistcc.py`), which skips
where the toolchain emits no `.zdebug_*` section so it never passes
vacuously; the plain and `SHF_COMPRESSED` `Gdb_Case`s still pass unchanged.

For the unchecked offsets (#671): inside
`ghcr.io/wiki-mod/distcc-ng-buildtools@sha256:2fe8e8005e36207026f37067be1ec9535fa7d042e3fe145ac8f9f3ac4dd5913c`
(Debian 13, `libelf-dev` 0.192-4), `h_fix_debug_info` was built with
`-fsanitize=address,undefined -fno-sanitize-recover=all` from this fork's
pre-#671 source, once with libelf and once with `--without-libelf` (raw
reader). It was run on a real `gcc -g` object, uncompressed and
`-gz=zlib`, plus 18 malformed variants of each: truncated to
0/4/5/16/48/63/64/100 bytes or half its length, `e_shoff` beyond the file
or near 2^64, `e_shstrndx` out of range, `e_shnum` = 0xFEFF,
`.debug_str` `sh_offset` beyond the file or near 2^64, `.debug_str`
`sh_size` beyond the file, string-table `sh_offset` beyond the file, and
`.debug_str` `sh_name` = 0x7FFFFFF0.

| Build | Malformed inputs | Sanitizer findings |
|---|---|---|
| raw reader (`--without-libelf`) | 36 | 22 (heap-buffer-overflow or SEGV) |
| libelf | 36 | 0 |

The same overflow also fails this fork's CI sanitizer job on the raw
reader: C build run
[46691338752](https://github.com/wiki-mod/distcc-ng/actions/runs/46691338752),
`SUMMARY: AddressSanitizer: heap-buffer-overflow src/fix_debug_info.c:200 in FindElfSection`,
triggered by `FixDebugInfoNonElf_Case`'s 48-byte truncated ELF64 object.

Full details: [wiki-mod/distcc-ng#398](https://github.com/wiki-mod/distcc-ng/issues/398).
