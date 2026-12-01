# `src/filename.c` fails the default `-Werror` build with glibc 2.43 (`strrchr()` result stored in a non-`const` pointer)

**Fork issue:** none filed
**Fixed by:** branch [`dev/filename-const-strrchr`](https://github.com/wiki-mod/distcc-ng/tree/dev/filename-const-strrchr) (pull request not yet opened)
**Upstream location:** `src/filename.c`, functions `dcc_find_basename()` and `dcc_output_from_source()`
**Checked against upstream commit:** [`8d569d19`](https://github.com/distcc/distcc/commit/8d569d192141615e26a3f0b65315822e7c814c3d) (`master`, checked 2026-12-01)
**Searched upstream issues/PRs for:** `strrchr`, `discarded-qualifiers`, `glibc 2.43` — found nothing related.

## The problem

glibc 2.43 changed the `strrchr()` declaration. Its `NEWS` entry reads:

> For ISO C23, the functions bsearch, memchr, strchr, strpbrk, strrchr,
> strstr, wcschr, wcspbrk, wcsrchr, wcsstr and wmemchr that return
> pointers into their input arrays now have definitions as macros that
> return a pointer to a const-qualified type when the input argument is
> a pointer to a const-qualified type.

Two functions in `src/filename.c` pass their `const char *sfile` argument
to `strrchr()` and assign the result to a `char *slash`. With glibc 2.43
and a compiler in C23 mode, that assignment drops the `const` qualifier.
GCC then reports `-Wdiscarded-qualifiers`. `configure.ac` adds `-Werror`
unless `--disable-Werror` is given, so the default build stops at
`src/filename.c`.

Neither function writes through `slash`; both only read the basename
after the last `/`. The fix is therefore a declaration change with no
behavior change.

## Upstream code (unchanged as of the commit above, upstream)

`src/filename.c:95-108`, `dcc_find_basename()`:

```c
const char * dcc_find_basename(const char *sfile)
{
    char *slash;

    if (!sfile)
        return sfile;

    slash = strrchr(sfile, '/');

    if (slash == NULL || slash[1] == '\0')
        return sfile;

    return slash+1;
}
```

`src/filename.c:323-335`, `dcc_output_from_source()`:

```c
int dcc_output_from_source(const char *sfile,
                           const char *out_extn,
                           char **ofile)
{
    char *slash;

    if ((slash = strrchr(sfile, '/')))
        sfile = slash+1;
```

## Fixed code (changed code as of the commit from distcc-ng fork)

Both declarations become `const char *slash;`:

```c
const char * dcc_find_basename(const char *sfile)
{
    const char *slash;
```

```c
int dcc_output_from_source(const char *sfile,
                           const char *out_extn,
                           char **ofile)
{
    const char *slash;
```

## Empirical verification

This fork's `src/filename.c` matches upstream at both locations. On this
fork's CI, the `ubuntu-latest` runner image is now `ubuntu-26.04`. Its
scheduled C build of unchanged `master` (run
[46425915664](https://github.com/wiki-mod/distcc-ng/actions/runs/46425915664))
stops with:

```
src/filename.c:102:11: error: assignment discards 'const' qualifier from pointer target type [-Werror=discarded-qualifiers]
src/filename.c:329:16: error: assignment discards 'const' qualifier from pointer target type [-Werror=discarded-qualifiers]
```

The same C build workflow on the fixed branch (run
[46691338752](https://github.com/wiki-mod/distcc-ng/actions/runs/46691338752))
builds and passes `make check` on the same runner image.
